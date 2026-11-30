use crate::ipc::client::IPC_QUICK_TIMEOUT;
use crate::models::{UpdateActionResult, UpdateStatus};
use crate::state::AppState;
use serde::de::DeserializeOwned;
use serde_json::{json, Value};

/// Read the current update status (update.status). Lightweight status query with a short timeout.
#[tauri::command]
pub async fn get_update_status(
    state: tauri::State<'_, AppState>,
) -> Result<UpdateStatus, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send_with_timeout("update.status", json!({}), IPC_QUICK_TIMEOUT)
        .await?;
    deserialize(&response, "update.status")
}

/// Trigger an immediate update check (update.check). Actual execution happens on the runtime worker thread,
/// and the result is posted back later via the update.status_changed event.
#[tauri::command]
pub async fn check_update(
    state: tauri::State<'_, AppState>,
) -> Result<UpdateActionResult, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send_with_timeout("update.check", json!({}), IPC_QUICK_TIMEOUT)
        .await?;
    deserialize(&response, "update.check")
}

/// Trigger download of the current candidate (update.download); once complete, the download path is posted back via an event.
#[tauri::command]
pub async fn download_update(
    state: tauri::State<'_, AppState>,
) -> Result<UpdateActionResult, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send_with_timeout("update.download", json!({}), IPC_QUICK_TIMEOUT)
        .await?;
    deserialize(&response, "update.download")
}

fn deserialize<T: DeserializeOwned>(
    response: &Value,
    method: &str,
) -> Result<T, String> {
    if !response["data"]["success"].as_bool().unwrap_or(false) {
        return Err(response["data"]["error"]
            .as_str()
            .unwrap_or(method)
            .to_string());
    }
    serde_json::from_value(response["data"]["result"].clone()).map_err(|e| e.to_string())
}
