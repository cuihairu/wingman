use crate::state::AppState;
use serde_json::json;

/// Start macro recording (runtime installs low-level hooks and starts a message pump thread to capture input events).
#[tauri::command]
pub async fn macro_record(state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client.send("macro.start", json!({})).await?;
	Ok(resp["data"]["result"].clone())
}

/// Stop recording and return the number of captured events.
#[tauri::command]
pub async fn macro_stop(state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client.send("macro.stop", json!({})).await?;
	Ok(resp["data"]["result"].clone())
}

/// Play back a macro. speed=100 means normal speed; repeat is the repeat count. Runs synchronously (including sleeps between events).
#[tauri::command]
pub async fn macro_play(
	state: tauri::State<'_, AppState>,
	speed: Option<u32>,
	repeat: Option<u32>,
) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client
		.send("macro.play", json!({ "speed": speed.unwrap_or(100), "repeat": repeat.unwrap_or(1) }))
		.await?;
	Ok(resp["data"]["result"].clone())
}

/// Query recording state: { recording, paused, eventCount }.
#[tauri::command]
pub async fn macro_status(state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client.send("macro.status", json!({})).await?;
	Ok(resp["data"]["result"].clone())
}

/// Save the current recording to a JSON file.
#[tauri::command]
pub async fn macro_save(state: tauri::State<'_, AppState>, path: String) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client.send("macro.save", json!({ "path": path })).await?;
	Ok(resp["data"]["result"].clone())
}

/// Load a macro from a JSON file.
#[tauri::command]
pub async fn macro_load(state: tauri::State<'_, AppState>, path: String) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client.send("macro.load", json!({ "path": path })).await?;
	Ok(resp["data"]["result"].clone())
}

/// Clear the current recording.
#[tauri::command]
pub async fn macro_clear(state: tauri::State<'_, AppState>) -> Result<serde_json::Value, String> {
	let mut client = state.ipc_client.lock().await;
	let resp = client.send("macro.clear", json!({})).await?;
	Ok(resp["data"]["result"].clone())
}
