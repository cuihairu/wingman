use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScriptInfo {
    pub id: String,
    pub name: String,
    pub path: String,
    pub size: u64,
    pub is_running: bool,
    /// loaded / running / paused / stopped / error / unknown
    pub state: String,
    pub error: String,
    /// Timestamp of the most recent load (epoch milliseconds)
    pub loaded_at: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScriptStatus {
    pub script_id: String,
    pub status: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SystemStatus {
    pub server: String,
    pub version: String,
    pub uptime: u64,
    pub running_scripts: u64,
    pub paused: bool,
    /// runtime -> Go server remote link (false by default on older runtimes)
    #[serde(default)]
    pub remote_connected: bool,
    /// Remote link state name (connected/connecting/reconnecting/disconnected/error/disabled)
    #[serde(default)]
    pub remote_state: String,
    /// From runtime's perspective: whether the local IPC client (this GUI) is online
    #[serde(default)]
    pub ipc_client_connected: bool,
    /// runtime run mode (RunMode numeric value)
    #[serde(default)]
    pub mode: u32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct VersionInfo {
    pub server: String,
    pub version: String,
    pub build_date: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct RuntimeInfo {
    pub paused: bool,
    pub uptime: u64,
    pub memory_usage: u64,
    pub cpu_usage: f64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScreenRegion {
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ScreenshotInfo {
    pub image: String,
    pub width: u32,
    pub height: u32,
    pub timestamp: u64,
    pub region: ScreenRegion,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MonitorInfo {
    pub id: i32,
    pub name: String,
    pub is_primary: bool,
    pub bounds: ScreenRegion,
}

/// Update manifest delivered by the server (release metadata).
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct UpdateManifest {
    pub version: String,
    pub url: String,
    pub sha256: String,
    pub size: u64,
    pub notes: String,
    pub mandatory: bool,
    /// Original filename at upload time (with extension, used for local file naming)
    pub file_name: String,
}

/// Update poller state snapshot (payload of update.status / check / download).
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "camelCase")]
pub struct UpdateStatus {
    /// Whether updates are enabled ([update] enabled and base_url non-empty)
    pub enabled: bool,
    pub available: bool,
    pub downloading: bool,
    pub downloaded: bool,
    pub local_version: String,
    pub candidate: UpdateManifest,
    /// On-disk path of the verified artifact (non-empty when downloaded=true)
    pub download_path: String,
    /// Timestamp of the most recent check (epoch milliseconds; 0 = never checked)
    pub last_check_ms: u64,
    pub last_error: String,
}

/// Acknowledgement of an async update.check / update.download trigger.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct UpdateActionResult {
    /// Whether the request was accepted (false when updates are disabled)
    pub started: bool,
    pub status: UpdateStatus,
}
