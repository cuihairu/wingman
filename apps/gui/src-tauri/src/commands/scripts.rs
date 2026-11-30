use crate::models::{ScriptInfo, ScriptStatus};
use crate::state::AppState;
use serde_json::json;
use std::env;
use std::fs;
use std::path::PathBuf;
use std::sync::Arc;
use tokio::sync::Mutex;

#[tauri::command]
pub async fn get_scripts(
    state: tauri::State<'_, AppState>,
) -> Result<Vec<ScriptInfo>, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client.send("script.list", json!({})).await?;

    if let Some(success) = response["data"]["success"].as_bool() {
        if success {
            if let Some(scripts) = response["data"]["result"]["scripts"].as_array() {
                return Ok(scripts
                    .iter()
                    .map(|s| ScriptInfo {
                        id: s["id"].as_str().unwrap_or("").to_string(),
                        name: s["name"].as_str().unwrap_or("").to_string(),
                        path: s["path"].as_str().unwrap_or("").to_string(),
                        size: s["size"].as_u64().unwrap_or(0),
                        is_running: s["isRunning"].as_bool().unwrap_or(false),
                        state: s["state"].as_str().unwrap_or("unknown").to_string(),
                        error: s["error"].as_str().unwrap_or("").to_string(),
                        loaded_at: s["loadedAt"].as_u64().unwrap_or(0),
                    })
                    .collect());
            }
        }
    }
    Err("Failed to get scripts".to_string())
}

#[tauri::command]
pub async fn start_script(
    state: tauri::State<'_, AppState>,
    id: String,
    path: Option<String>,
) -> Result<ScriptStatus, String> {
    let mut client = state.ipc_client.lock().await;
    let script_path = path
        .filter(|value| !value.trim().is_empty())
        .unwrap_or_else(|| script_path_from_id(&id));
    let response = client
        .send("script.start", json!({ "path": script_path }))
        .await?;

    if let Some(success) = response["data"]["success"].as_bool() {
        if success {
            return Ok(ScriptStatus {
                script_id: response["data"]["result"]["scriptId"]
                    .as_str()
                    .unwrap_or("")
                    .to_string(),
                status: response["data"]["result"]["status"]
                    .as_str()
                    .unwrap_or("")
                    .to_string(),
            });
        }
    }
    Err("Failed to start script".to_string())
}

#[tauri::command]
pub async fn stop_script(
    state: tauri::State<'_, AppState>,
    script_id: String,
) -> Result<String, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send("script.stop", json!({ "scriptId": script_id }))
        .await?;

    if let Some(success) = response["data"]["success"].as_bool() {
        if success {
            return Ok("Script stopped".to_string());
        }
    }
    Err("Failed to stop script".to_string())
}

/// Single-script lifecycle control (thin wrapper shared by pause/resume/unload/restart).
async fn script_lifecycle_command(
    state: &tauri::State<'_, AppState>,
    script_id: &str,
    method: &str,
) -> Result<(), String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send(method, json!({ "scriptId": script_id }))
        .await?;

    if response["data"]["success"].as_bool().unwrap_or(false) {
        return Ok(());
    }
    Err(response["data"]["error"]
        .as_str()
        .unwrap_or("script command failed")
        .to_string())
}

#[tauri::command]
pub async fn pause_script(
    state: tauri::State<'_, AppState>,
    script_id: String,
) -> Result<(), String> {
    script_lifecycle_command(&state, &script_id, "script.pause").await
}

#[tauri::command]
pub async fn resume_script(
    state: tauri::State<'_, AppState>,
    script_id: String,
) -> Result<(), String> {
    script_lifecycle_command(&state, &script_id, "script.resume").await
}

#[tauri::command]
pub async fn restart_script(
    state: tauri::State<'_, AppState>,
    script_id: String,
) -> Result<(), String> {
    script_lifecycle_command(&state, &script_id, "script.restart").await
}

#[tauri::command]
pub async fn unload_script(
    state: tauri::State<'_, AppState>,
    script_id: String,
) -> Result<(), String> {
    script_lifecycle_command(&state, &script_id, "script.unload").await
}

#[tauri::command]
pub async fn start_active_profile_scripts(
    state: tauri::State<'_, AppState>,
) -> Result<Vec<ScriptStatus>, String> {
    start_active_profile_scripts_with_client(&state.ipc_client).await
}

#[tauri::command]
pub async fn stop_active_profile_scripts(
    state: tauri::State<'_, AppState>,
) -> Result<u64, String> {
    stop_active_profile_scripts_with_client(&state.ipc_client).await
}

pub async fn start_active_profile_scripts_with_client(
    ipc_client: &Arc<Mutex<crate::ipc::client::IpcClient>>,
) -> Result<Vec<ScriptStatus>, String> {
    let script_paths = active_profile_script_paths()?;
    if script_paths.is_empty() {
        return Err("Active profile has no scripts".to_string());
    }

    let mut client = ipc_client.lock().await;
    let mut results = Vec::new();

    for path in script_paths {
        let response = client.send("script.start", json!({ "path": path })).await?;
        if let Some(success) = response["data"]["success"].as_bool() {
            if success {
                results.push(ScriptStatus {
                    script_id: response["data"]["result"]["scriptId"]
                        .as_str()
                        .unwrap_or("")
                        .to_string(),
                    status: response["data"]["result"]["status"]
                        .as_str()
                        .unwrap_or("")
                        .to_string(),
                });
                continue;
            }
        }

        return Err(response["data"]["error"]
            .as_str()
            .unwrap_or("Failed to start active profile scripts")
            .to_string());
    }

    Ok(results)
}

pub async fn stop_active_profile_scripts_with_client(
    ipc_client: &Arc<Mutex<crate::ipc::client::IpcClient>>,
) -> Result<u64, String> {
    let script_paths = active_profile_script_paths()?;
    if script_paths.is_empty() {
        return Err("Active profile has no scripts".to_string());
    }

    let mut client = ipc_client.lock().await;
    let response = client.send("script.list", json!({})).await?;
    let scripts = response["data"]["result"]["scripts"]
        .as_array()
        .ok_or("Failed to list scripts".to_string())?;

    let mut stopped = 0u64;
    for script in scripts {
        let path = script["path"].as_str().unwrap_or("");
        if !script_paths.iter().any(|candidate| candidate == path) {
            continue;
        }

        let script_id = script["id"].as_str().unwrap_or("");
        if script_id.is_empty() {
            continue;
        }

        client.send("script.stop", json!({ "scriptId": script_id })).await?;
        stopped += 1;
    }

    Ok(stopped)
}

fn active_profile_script_paths() -> Result<Vec<String>, String> {
    let active_id = fs::read_to_string(active_profile_path())
        .map(|value| value.trim().to_string())
        .unwrap_or_default();
    if active_id.is_empty() {
        return Err("No active profile".to_string());
    }

    // Reuse the profiles module's fail-closed validation, consistent with
    // profile_path semantics, to avoid out-of-bounds reads if active_profile.txt
    // is tampered with to contain a path-traversal id.
    let profile_path = crate::commands::profiles::profile_path(&active_id)?;
    let content = fs::read_to_string(&profile_path).map_err(|e| e.to_string())?;
    let profile: serde_json::Value = serde_json::from_str(&content).map_err(|e| e.to_string())?;
    let scripts = profile["scripts"]
        .as_array()
        .ok_or("Active profile scripts is not an array".to_string())?;

    let mut result = Vec::new();
    for script in scripts {
        let path = script["path"].as_str().unwrap_or("").trim();
        if !path.is_empty() && !result.iter().any(|existing| existing == path) {
            result.push(path.to_string());
        }
    }

    Ok(result)
}

fn profiles_dir() -> PathBuf {
    let mut path = local_data_dir();
    path.push("wingman");
    path.push("profiles");
    path
}

fn active_profile_path() -> PathBuf {
    let mut path = profiles_dir();
    path.pop();
    path.push("active_profile.txt");
    path
}

fn script_path_from_id(id: &str) -> String {
    let value = id.trim();
    if value.contains('/') || value.contains('\\') || value.ends_with(".lua") || value.ends_with(".py") {
        return value.to_string();
    }
    format!("scripts/{}.lua", value)
}

/// Local data directory (Windows %LOCALAPPDATA% / macOS ~/Library/Application Support / Linux XDG_DATA_HOME).
/// Shared by profiles persistence and script_files' scripts-root setting.
pub(crate) fn local_data_dir() -> PathBuf {
    #[cfg(windows)]
    {
        if let Some(value) = env::var_os("LOCALAPPDATA") {
            return PathBuf::from(value);
        }
        if let Some(value) = env::var_os("APPDATA") {
            return PathBuf::from(value);
        }
    }

    #[cfg(target_os = "macos")]
    {
        if let Some(value) = env::var_os("HOME") {
            return PathBuf::from(value).join("Library").join("Application Support");
        }
    }

    #[cfg(all(unix, not(target_os = "macos")))]
    {
        if let Some(value) = env::var_os("XDG_DATA_HOME") {
            return PathBuf::from(value);
        }
        if let Some(value) = env::var_os("HOME") {
            return PathBuf::from(value).join(".local").join("share");
        }
    }

    PathBuf::from(".")
}
