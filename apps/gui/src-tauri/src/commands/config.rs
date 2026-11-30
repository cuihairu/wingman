use crate::ipc::client::IPC_QUICK_TIMEOUT;
use crate::state::AppState;
use serde::{Deserialize, Serialize};
use serde_json::json;

/// Runtime's remote registration config (read/written via config.getRemote / config.setRemote,
/// local IPC only — remote config cannot be changed from the Go server side; see the architecture decision docs).
#[derive(Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RemoteConfig {
    pub server_ip: String,
    pub server_port: u16,
    pub register_token: String,
    pub challenge_auth: bool,
}

#[tauri::command]
pub async fn get_remote_config(
    state: tauri::State<'_, AppState>,
) -> Result<RemoteConfig, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send_with_timeout("config.getRemote", json!({}), IPC_QUICK_TIMEOUT)
        .await?;

    if response["data"]["success"].as_bool() == Some(true) {
        let result = &response["data"]["result"];
        return Ok(RemoteConfig {
            server_ip: result["serverIp"].as_str().unwrap_or("").to_string(),
            server_port: result["serverPort"].as_u64().unwrap_or(0) as u16,
            register_token: result["registerToken"].as_str().unwrap_or("").to_string(),
            challenge_auth: result["challengeAuth"].as_bool().unwrap_or(false),
        });
    }
    Err(response["data"]["error"]
        .as_str()
        .unwrap_or("Failed to get remote config")
        .to_string())
}

#[tauri::command]
pub async fn set_remote_config(
    state: tauri::State<'_, AppState>,
    server_ip: String,
    server_port: u16,
    register_token: String,
    challenge_auth: bool,
) -> Result<RemoteConfig, String> {
    let mut client = state.ipc_client.lock().await;
    let response = client
        .send(
            "config.setRemote",
            json!({
                "serverIp": server_ip,
                "serverPort": server_port,
                "registerToken": register_token,
                "challengeAuth": challenge_auth,
            }),
        )
        .await?;

    if response["data"]["success"].as_bool() == Some(true) {
        let result = &response["data"]["result"];
        return Ok(RemoteConfig {
            server_ip: result["serverIp"].as_str().unwrap_or("").to_string(),
            server_port: result["serverPort"].as_u64().unwrap_or(0) as u16,
            register_token: result["registerToken"].as_str().unwrap_or("").to_string(),
            challenge_auth: result["challengeAuth"].as_bool().unwrap_or(false),
        });
    }
    Err(response["data"]["error"]
        .as_str()
        .unwrap_or("Failed to set remote config")
        .to_string())
}
