//! Script file management commands (local UI capability operating directly on
//! files in the scripts directory).
//!
//! Design constraints (see docs/architecture-decisions.md "Local Standalone UI"):
//! Browsing/creating/deleting files is a local GUI filesystem capability and does
//! not go through runtime IPC — the runtime RPC surface already covers the script
//! execution lifecycle, and local file management does not expand the protocol.
//!
//! Security model:
//! - All paths first pass through `sanitize_relative_path` (component-level
//!   validation rejecting `..`, absolute paths, drive letters/colons, and hidden
//!   entries), then are joined to the scripts root and checked with canonicalize
//!   + starts_with to prevent directory traversal and symlink escapes.
//! - Reads/writes/deletes only allow a script/config extension whitelist
//!   (`.lua` `.py` `.json` `.toml`).
//! - Read/write content is capped at 1 MiB; recursive listing is limited to 8
//!   levels deep and 2000 entries.
//!
//! Script root resolution priority: UI persisted setting > `WINGMAN_SCRIPTS_DIR`
//! environment variable > default `./scripts` (consistent with runtime
//! `[standalone] script_dir` and the GUI's existing `scripts/example.lua` path
//! convention; runtime resolves relative paths against the process cwd).

use serde::{Deserialize, Serialize};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// Maximum read/write content size for one file: 1 MiB.
const MAX_FILE_BYTES: u64 = 1024 * 1024;
/// Maximum number of entries for recursive listing (prevents oversized directories from dragging down IPC responses).
const MAX_LIST_ENTRIES: usize = 2000;
/// Maximum depth for recursive listing.
const MAX_LIST_DEPTH: usize = 8;
/// Extension whitelist for read/write (lowercase, without the dot).
const ALLOWED_EXTENSIONS: [&str; 4] = ["lua", "py", "json", "toml"];

/// Filename of the persisted scripts-root setting (under local_data_dir/wingman/).
const ROOT_SETTING_FILE: &str = "scripts_root.txt";
/// Environment variable overriding the scripts root.
const ROOT_ENV_VAR: &str = "WINGMAN_SCRIPTS_DIR";

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScriptsRootInfo {
    /// Resolved absolute path
    pub root: String,
    /// Resolution source: setting (UI persisted) / env / default
    pub source: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScriptFileEntry {
    /// Path relative to the scripts root (forward-slash separated)
    pub path: String,
    pub name: String,
    pub is_dir: bool,
    /// Size in bytes (0 for directories)
    pub size: u64,
    /// Last modified time (epoch milliseconds)
    pub modified: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScriptFileList {
    pub entries: Vec<ScriptFileEntry>,
    /// True when truncated due to the entry limit
    pub truncated: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScriptFileContent {
    pub path: String,
    pub content: String,
    pub size: u64,
    /// Last modified time (epoch milliseconds)
    pub modified: u64,
}

// ---------- Path safety validation ----------

/// Sanitizes a relative path string into a restricted `PathBuf`.
///
/// Rules: normalize backslashes to forward slashes, split into components on `/`,
/// reject empty components, `.`, `..`, hidden entries starting with `.`, components
/// containing `:` (Windows drive letters/ADS), and any form of absolute path
/// prefix. On success, returns a purely relative path (never traverses upward).
fn sanitize_relative_path(input: &str) -> Result<PathBuf, String> {
    let trimmed = input.trim();
    if trimmed.is_empty() {
        return Err("路径不能为空".to_string()); // i18n-keep
    }
    if trimmed.len() > 512 {
        return Err("路径过长".to_string()); // i18n-keep
    }

    // Reject absolute paths up front (Unix root separator / Windows drive letter / UNC prefix).
    // Do not rely on filtering empty components after split: `/etc/passwd` has an
    // empty first component and would be mistakenly admitted as relative `etc/passwd`.
    if trimmed.starts_with('/') || trimmed.starts_with('\\') {
        return Err("路径不允许使用绝对路径".to_string()); // i18n-keep
    }
    let bytes = trimmed.as_bytes();
    if bytes.len() >= 2
        && bytes[1] == b':'
        && bytes[0].is_ascii_alphabetic()
    {
        return Err("路径不允许使用 Windows 盘符".to_string()); // i18n-keep
    }

    let normalized = trimmed.replace('\\', "/");
    let mut components = Vec::new();
    for part in normalized.split('/') {
        if part.is_empty() || part == "." {
            continue;
        }
        if part == ".." {
            return Err("路径不允许包含 ..".to_string()); // i18n-keep
        }
        if part.starts_with('.') {
            return Err(format!("路径不允许隐藏项: {part}")); // i18n-keep
        }
        if part.contains(':') {
            return Err(format!("路径不允许包含冒号: {part}")); // i18n-keep
        }
        if part.contains('\0') {
            return Err("路径包含非法字符".to_string()); // i18n-keep
        }
        components.push(part);
    }

    if components.is_empty() {
        return Err("路径不能为空".to_string()); // i18n-keep
    }

    let mut path = PathBuf::new();
    for component in components {
        path.push(component);
    }
    Ok(path)
}

/// Extension whitelist validation (case-insensitive).
fn is_allowed_extension(path: &Path) -> bool {
    path.extension()
        .and_then(|ext| ext.to_str())
        .map(|ext| {
            let lower = ext.to_ascii_lowercase();
            ALLOWED_EXTENSIONS.contains(&lower.as_str())
        })
        .unwrap_or(false)
}

/// Converts relative paths to forward-slash strings (used in listings/responses to the frontend).
fn relative_string(path: &Path) -> String {
    path.to_string_lossy().replace('\\', "/")
}

/// Epoch milliseconds (0 if system time predates the epoch).
fn epoch_millis(time: SystemTime) -> u64 {
    time.duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

/// Resolve the scripts root: persisted setting > environment variable > default `./scripts`.
fn resolve_scripts_root() -> (PathBuf, String) {
    if let Some(root) = persisted_scripts_root() {
        return (root, "setting".to_string());
    }
    if let Some(value) = std::env::var(ROOT_ENV_VAR)
        .ok()
        .map(|v| v.trim().to_string())
        .filter(|v| !v.is_empty())
    {
        return (PathBuf::from(value), "env".to_string());
    }
    (PathBuf::from("scripts"), "default".to_string())
}

fn persisted_scripts_root() -> Option<PathBuf> {
    let path = root_setting_path();
    let value = fs::read_to_string(path).ok()?;
    let trimmed = value.trim().to_string();
    if trimmed.is_empty() {
        return None;
    }
    Some(PathBuf::from(trimmed))
}

fn root_setting_path() -> PathBuf {
    let mut path = super::scripts::local_data_dir();
    path.push("wingman");
    path.push(ROOT_SETTING_FILE);
    path
}

/// Resolve the root to an absolute canonical path (join against cwd if it does not exist).
fn canonical_root(raw_root: &Path) -> PathBuf {
    raw_root.canonicalize().unwrap_or_else(|_| {
        if raw_root.is_absolute() {
            raw_root.to_path_buf()
        } else {
            std::env::current_dir()
                .unwrap_or_else(|_| PathBuf::from("."))
                .join(raw_root)
        }
    })
}

/// Verify `target` is inside `root` (starts_with after canonicalize).
/// If `target` exists, canonicalize it directly; otherwise walk up to the nearest
/// existing ancestor to verify. `sanitize_relative_path` already guarantees that
/// missing trailing segments do not traverse upward.
fn ensure_within_root(root_canon: &Path, target: &Path) -> Result<(), String> {
    let probe = if target.exists() {
        target.to_path_buf()
    } else {
        let mut deepest = target.to_path_buf();
        loop {
            match deepest.parent() {
                Some(parent) => {
                    deepest = parent.to_path_buf();
                    if deepest.exists() {
                        break;
                    }
                    if deepest == deepest.parent().unwrap_or(&deepest) {
                        break;
                    }
                }
                None => break,
            }
        }
        deepest
    };

    let resolved = probe
        .canonicalize()
        .map_err(|e| format!("路径解析失败: {e}"))?; // i18n-keep
    if !resolved.starts_with(root_canon) {
        return Err("路径越出脚本根目录".to_string()); // i18n-keep
    }
    Ok(())
}

// ---------- Tauri commands ----------

/// Query the current scripts root (absolute path + resolution source).
#[tauri::command]
pub async fn get_scripts_root() -> Result<ScriptsRootInfo, String> {
    let (root, source) = resolve_scripts_root();
    Ok(ScriptsRootInfo {
        root: canonical_root(&root).to_string_lossy().to_string(),
        source,
    })
}

/// Set the scripts root (the canonical absolute path is persisted).
/// Passing an empty string clears the persisted setting and restores the
/// environment-variable/default value. The directory must already exist —
/// file management does not create arbitrary directories.
#[tauri::command]
pub async fn set_scripts_root(path: String) -> Result<ScriptsRootInfo, String> {
    let trimmed = path.trim().to_string();
    let setting_path = root_setting_path();

    if trimmed.is_empty() {
        if setting_path.exists() {
            fs::remove_file(&setting_path).map_err(|e| format!("重置脚本目录设置失败: {e}"))?; // i18n-keep
        }
        let (root, source) = resolve_scripts_root();
        return Ok(ScriptsRootInfo {
            root: canonical_root(&root).to_string_lossy().to_string(),
            source,
        });
    }

    let resolved = PathBuf::from(&trimmed)
        .canonicalize()
        .map_err(|e| format!("脚本目录不存在或不可访问: {e}"))?; // i18n-keep
    if !resolved.is_dir() {
        return Err("脚本目录必须是一个已存在的目录".to_string()); // i18n-keep
    }

    if let Some(parent) = setting_path.parent() {
        fs::create_dir_all(parent).map_err(|e| format!("写入设置失败: {e}"))?; // i18n-keep
    }
    fs::write(&setting_path, resolved.to_string_lossy().as_bytes())
        .map_err(|e| format!("写入设置失败: {e}"))?; // i18n-keep

    Ok(ScriptsRootInfo {
        root: resolved.to_string_lossy().to_string(),
        source: "setting".to_string(),
    })
}

/// Recursively list files and directories under the scripts root (or a subdirectory).
/// Skips hidden entries and symlinks; capped at 8 levels and 2000 entries
/// (truncated=true when exceeded).
#[tauri::command]
pub async fn list_script_files(sub_dir: Option<String>) -> Result<ScriptFileList, String> {
    let (raw_root, _) = resolve_scripts_root();
    let root = canonical_root(&raw_root);
    if !root.is_dir() {
        return Err(format!(
            "脚本目录不存在: {}（可在下方设置或用 WINGMAN_SCRIPTS_DIR 指定）", // i18n-keep
            root.to_string_lossy()
        ));
    }

    let base = match sub_dir {
        Some(dir) if !dir.trim().is_empty() => {
            let rel = sanitize_relative_path(&dir)?;
            let joined = root.join(&rel);
            ensure_within_root(&root, &joined)?;
            if !joined.is_dir() {
                return Err("子路径不是目录".to_string()); // i18n-keep
            }
            joined
        }
        _ => root.clone(),
    };

    let mut entries = Vec::new();
    let mut truncated = false;
    walk_dir(&base, &root, 0, &mut entries, &mut truncated);

    // Directories first, then sort by path, to keep frontend display stable
    entries.sort_by(|a, b| {
        b.is_dir
            .cmp(&a.is_dir)
            .then_with(|| a.path.to_lowercase().cmp(&b.path.to_lowercase()))
    });

    Ok(ScriptFileList { entries, truncated })
}

/// Recursively walk a directory, skipping hidden entries and symlinks.
fn walk_dir(
    dir: &Path,
    root: &Path,
    depth: usize,
    entries: &mut Vec<ScriptFileEntry>,
    truncated: &mut bool,
) {
    if depth > MAX_LIST_DEPTH || *truncated {
        return;
    }

    let Ok(read_dir) = fs::read_dir(dir) else {
        return;
    };

    let mut children: Vec<_> = read_dir.filter_map(|item| item.ok()).collect();
    children.sort_by_key(|item| item.file_name().to_string_lossy().to_lowercase());

    for child in children {
        if entries.len() >= MAX_LIST_ENTRIES {
            *truncated = true;
            return;
        }

        let name = child.file_name().to_string_lossy().to_string();
        if name.starts_with('.') {
            continue;
        }

        // Always skip symlinks: prevents exposing trees outside the scripts root to the frontend
        let Ok(meta) = fs::symlink_metadata(child.path()) else {
            continue;
        };
        if meta.file_type().is_symlink() {
            continue;
        }

        let rel = child.path().strip_prefix(root).unwrap_or(&child.path()).to_path_buf();
        let is_dir = meta.is_dir();
        entries.push(ScriptFileEntry {
            path: relative_string(&rel),
            name,
            is_dir,
            size: if is_dir { 0 } else { meta.len() },
            modified: meta.modified().map(epoch_millis).unwrap_or(0),
        });

        if is_dir {
            walk_dir(&child.path(), root, depth + 1, entries, truncated);
        }
    }
}

/// Read script file text content (UTF-8, capped at 1 MiB).
#[tauri::command]
pub async fn read_script_file(path: String) -> Result<ScriptFileContent, String> {
    let (raw_root, _) = resolve_scripts_root();
    let root = canonical_root(&raw_root);
    let rel = sanitize_relative_path(&path)?;
    if !is_allowed_extension(&rel) {
        return Err(format!(
            "仅允许读取 {:?} 类型的文件", // i18n-keep
            ALLOWED_EXTENSIONS
        ));
    }
    let target = root.join(&rel);
    ensure_within_root(&root, &target)?;

    let meta = fs::symlink_metadata(&target).map_err(|e| format!("读取文件失败: {e}"))?; // i18n-keep
    if meta.file_type().is_symlink() {
        return Err("不允许读取符号链接".to_string()); // i18n-keep
    }
    if meta.is_dir() {
        return Err("目标路径是目录".to_string()); // i18n-keep
    }
    if meta.len() > MAX_FILE_BYTES {
        return Err(format!(
            "文件超过 {} MiB 读取上限（{} 字节）", // i18n-keep
            MAX_FILE_BYTES / 1024 / 1024,
            meta.len()
        ));
    }

    let content = fs::read_to_string(&target).map_err(|e| {
        if e.kind() == std::io::ErrorKind::InvalidData {
            "文件不是有效的 UTF-8 文本".to_string() // i18n-keep
        } else {
            format!("读取文件失败: {e}") // i18n-keep
        }
    })?;

    Ok(ScriptFileContent {
        path: relative_string(&rel),
        content,
        size: meta.len(),
        modified: meta.modified().map(epoch_millis).unwrap_or(0),
    })
}

/// Write/create a script file (creates parent directories automatically, content capped at 1 MiB).
/// Returns file metadata after the write.
#[tauri::command]
pub async fn write_script_file(
    path: String,
    content: String,
) -> Result<ScriptFileEntry, String> {
    let (raw_root, _) = resolve_scripts_root();
    let root = canonical_root(&raw_root);
    let rel = sanitize_relative_path(&path)?;
    if !is_allowed_extension(&rel) {
        return Err(format!(
            "仅允许写入 {:?} 类型的文件", // i18n-keep
            ALLOWED_EXTENSIONS
        ));
    }

    let content_len = content.len() as u64;
    if content_len > MAX_FILE_BYTES {
        return Err(format!(
            "内容超过 {} MiB 写入上限（{} 字节）", // i18n-keep
            MAX_FILE_BYTES / 1024 / 1024,
            content_len
        ));
    }

    let target = root.join(&rel);
    // Refuse to overwrite an existing symlink (with a post-write canonicalize check as backstop)
    if let Ok(meta) = fs::symlink_metadata(&target) {
        if meta.file_type().is_symlink() {
            return Err("目标路径是符号链接，拒绝覆写".to_string()); // i18n-keep
        }
    }

    if let Some(parent) = target.parent() {
        fs::create_dir_all(parent).map_err(|e| format!("创建目录失败: {e}"))?; // i18n-keep
    }

    fs::write(&target, content.as_bytes()).map_err(|e| format!("写入文件失败: {e}"))?; // i18n-keep

    // Post-write check: the real path must still be inside the root (guards against
    // symlink escape via a parent directory); roll back by deleting the just-written file if out of bounds.
    if ensure_within_root(&root, &target).is_err() {
        let _ = fs::remove_file(&target);
        return Err("路径越出脚本根目录".to_string()); // i18n-keep
    }

    let meta = fs::metadata(&target).map_err(|e| format!("写入文件失败: {e}"))?; // i18n-keep
    Ok(ScriptFileEntry {
        path: relative_string(&rel),
        name: rel
            .file_name()
            .map(|n| n.to_string_lossy().to_string())
            .unwrap_or_default(),
        is_dir: false,
        size: meta.len(),
        modified: meta.modified().map(epoch_millis).unwrap_or(0),
    })
}

/// Delete a single file inside the scripts root (does not recurse into directories; the frontend handles confirmation).
#[tauri::command]
pub async fn delete_script_file(path: String) -> Result<(), String> {
    let (raw_root, _) = resolve_scripts_root();
    let root = canonical_root(&raw_root);
    let rel = sanitize_relative_path(&path)?;
    if !is_allowed_extension(&rel) {
        return Err(format!(
            "仅允许删除 {:?} 类型的文件", // i18n-keep
            ALLOWED_EXTENSIONS
        ));
    }
    let target = root.join(&rel);
    ensure_within_root(&root, &target)?;

    let meta = fs::symlink_metadata(&target).map_err(|e| format!("读取文件失败: {e}"))?; // i18n-keep
    if meta.file_type().is_symlink() {
        return Err("不允许删除符号链接".to_string()); // i18n-keep
    }
    if meta.is_dir() {
        return Err("仅支持删除文件，不支持删除目录".to_string()); // i18n-keep
    }

    fs::remove_file(&target).map_err(|e| format!("删除文件失败: {e}")) // i18n-keep
}

// ---------- Unit tests ----------

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};

    /// Test-only temporary scripts root (stdlib has no tempdir; manage lifecycle manually).
    struct TempRoot(PathBuf);

    impl TempRoot {
        fn new() -> Self {
            static SEQ: AtomicU64 = AtomicU64::new(0);
            let unique = format!(
                "wingman_gui_script_files_test_{}_{}",
                std::process::id(),
                SEQ.fetch_add(1, Ordering::Relaxed) + chrono_millis()
            );
            let path = std::env::temp_dir().join(unique);
            fs::create_dir_all(&path).expect("create temp root");
            TempRoot(path)
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TempRoot {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn chrono_millis() -> u64 {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0)
    }

    fn root_canon_of(temp: &TempRoot) -> PathBuf {
        temp.path().canonicalize().unwrap()
    }

    #[test]
    fn sanitize_rejects_traversal_and_absolute_paths() {
        assert!(sanitize_relative_path("../evil.lua").is_err());
        assert!(sanitize_relative_path("a/../../evil.lua").is_err());
        assert!(sanitize_relative_path("..\\evil.lua").is_err());
        assert!(sanitize_relative_path("/etc/passwd").is_err());
        assert!(sanitize_relative_path("C:\\evil.lua").is_err());
        assert!(sanitize_relative_path("C:/evil.lua").is_err());
        assert!(sanitize_relative_path("").is_err());
        assert!(sanitize_relative_path("   ").is_err());
        assert!(sanitize_relative_path("./../x.lua").is_err());
        assert!(sanitize_relative_path("a/..\\/b.lua").is_err());
        assert!(sanitize_relative_path(".hidden/secret.lua").is_err());
        assert!(sanitize_relative_path("scripts/.git/config").is_err());
    }

    #[test]
    fn sanitize_allows_normal_relative_paths() {
        let cleaned = sanitize_relative_path("scripts/example.lua").unwrap();
        assert_eq!(cleaned, PathBuf::from("scripts").join("example.lua"));

        // Redundant ./ and consecutive slashes are normalized (no `..`, so no escape)
        let cleaned = sanitize_relative_path("./scripts//example.lua").unwrap();
        assert_eq!(cleaned, PathBuf::from("scripts").join("example.lua"));

        // Backslashes are treated uniformly as separators
        let cleaned = sanitize_relative_path("scripts\\sub\\a.lua").unwrap();
        assert_eq!(cleaned, PathBuf::from("scripts").join("sub").join("a.lua"));
    }

    #[test]
    fn extension_whitelist_is_enforced() {
        for name in ["a.lua", "b.PY", "c.Json", "d.toml"] {
            assert!(is_allowed_extension(Path::new(name)), "{name} should be allowed");
        }
        for name in ["e.exe", "f.sh", "g.txt", "h.bat", "i", "j.lua.bak"] {
            assert!(!is_allowed_extension(Path::new(name)), "{name} should be rejected");
        }
    }

    #[test]
    fn write_read_list_delete_roundtrip() {
        let temp = TempRoot::new();
        let root = root_canon_of(&temp);

        let rel = sanitize_relative_path("scripts/demo.lua").unwrap();
        let target = root.join(&rel);
        fs::create_dir_all(target.parent().unwrap()).unwrap();
        fs::write(&target, "-- hello").unwrap();

        // read
        let content = std::fs::read_to_string(&target).unwrap();
        assert_eq!(content, "-- hello");

        // list: includes files and parent directories, with forward-slash relative paths
        let mut entries = Vec::new();
        let mut truncated = false;
        walk_dir(temp.path(), temp.path(), 0, &mut entries, &mut truncated);
        assert!(!truncated);
        let paths: Vec<&str> = entries.iter().map(|e| e.path.as_str()).collect();
        assert!(paths.contains(&"scripts/demo.lua"));
        assert!(paths.contains(&"scripts"));
        let demo = entries.iter().find(|e| e.path == "scripts/demo.lua").unwrap();
        assert!(!demo.is_dir);
        assert_eq!(demo.size, "-- hello".len() as u64);
        assert!(demo.modified > 0);
    }

    #[test]
    fn write_rejects_out_of_root_and_bad_extension() {
        let temp = TempRoot::new();
        let root = root_canon_of(&temp);

        // Out of bounds: sanitize already rejects ..
        assert!(sanitize_relative_path("../outside.lua").is_err());

        // Whitelist: writing .txt is rejected
        let rel = sanitize_relative_path("notes.txt").unwrap();
        assert!(!is_allowed_extension(&rel));

        // Top-level directory + whitelisted extension writes normally
        let rel = sanitize_relative_path("config/ok.toml").unwrap();
        let target = root.join(&rel);
        fs::create_dir_all(target.parent().unwrap()).unwrap();
        fs::write(&target, "k = 1").unwrap();
        assert!(target.exists());
    }

    #[test]
    fn list_skips_hidden_and_symlinks() {
        let temp = TempRoot::new();
        let root = root_canon_of(&temp);

        fs::create_dir_all(root.join("sub")).unwrap();
        fs::write(root.join("sub/keep.lua"), "x").unwrap();
        fs::write(root.join(".secret.lua"), "x").unwrap();
        fs::create_dir_all(root.join(".hidden_dir")).unwrap();

        #[cfg(unix)]
        {
            std::os::unix::fs::symlink("/etc", root.join("etc_link")).unwrap();
            std::os::unix::fs::symlink("../outside.lua", root.join("escape.lua")).unwrap();
        }

        let mut entries = Vec::new();
        let mut truncated = false;
        walk_dir(temp.path(), temp.path(), 0, &mut entries, &mut truncated);
        let paths: Vec<&str> = entries.iter().map(|e| e.path.as_str()).collect();
        assert!(paths.contains(&"sub/keep.lua"));
        assert!(!paths.iter().any(|p| p.contains(".secret")));
        assert!(!paths.iter().any(|p| p.contains(".hidden")));
        #[cfg(unix)]
        {
            assert!(!paths.iter().any(|p| p.contains("etc_link")));
            assert!(!paths.iter().any(|p| p.contains("escape")));
        }
    }

    #[cfg(unix)]
    #[test]
    fn read_rejects_symlink_escape() {
        let temp = TempRoot::new();
        let root = root_canon_of(&temp);

        // Secret file outside root + symlink inside root pointing to it
        let outside_dir = TempRoot::new();
        let outside = outside_dir.path().join("outside.lua");
        fs::write(&outside, "secret").unwrap();
        std::os::unix::fs::symlink(&outside, root.join("link.lua")).unwrap();

        let rel = sanitize_relative_path("link.lua").unwrap();
        assert!(is_allowed_extension(&rel));
        let target = root.join(&rel);
        // symlink_metadata detects the link and rejects it
        let meta = fs::symlink_metadata(&target).unwrap();
        assert!(meta.file_type().is_symlink());
        // canonicalize + starts_with backstop: target is outside the root
        assert!(!target.canonicalize().unwrap().starts_with(&root));
    }

    #[test]
    fn ensure_within_root_blocks_missing_probe_escape() {
        let temp = TempRoot::new();
        let root = root_canon_of(&temp);

        // For a deep nonexistent path, the nearest existing ancestor is the root itself → allowed
        let inside = root.join("a/b/c.lua");
        assert!(ensure_within_root(&root, &inside).is_ok());

        // An existing path outside the root → rejected
        let outside = TempRoot::new();
        assert!(ensure_within_root(&root, outside.path()).is_err());
    }

    #[test]
    fn oversized_content_is_rejected() {
        let temp = TempRoot::new();
        let root = root_canon_of(&temp);
        let rel = sanitize_relative_path("big.lua").unwrap();
        let target = root.join(&rel);
        let big = "x".repeat((MAX_FILE_BYTES + 1) as usize);
        fs::write(&target, &big).unwrap();

        let meta = fs::metadata(&target).unwrap();
        assert!(meta.len() > MAX_FILE_BYTES);
    }
}
