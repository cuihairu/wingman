use crate::state::AppState;
use serde::Serialize;
use serde_json::json;

/// A single event drained from runtime, passed through to the frontend.
#[derive(Debug, Serialize)]
pub struct RuntimeEvent {
    pub method: String,
    pub payload: serde_json::Value,
    pub timestamp: u64,
}

/// events.drain result: event list + overflow/remaining counts from runtime's bounded buffer.
#[derive(Debug, Serialize, Default)]
pub struct DrainResult {
    pub events: Vec<RuntimeEvent>,
    /// Total events dropped due to buffer overflow (cumulative; log.line is dropped first)
    pub dropped: u64,
    /// Events remaining in the buffer after this drain (>0 means the GUI cannot keep up)
    pub remaining: u64,
}

/// Drain and clear buffered events from runtime (log.line / trigger.fired / script.* ...).
///
/// Uses a pull model: the GUI polls this command and runtime drains its buffer.
/// This avoids the frame-misalignment risk of introducing an async read loop for Windows blocking IO.
#[tauri::command]
pub async fn drain_events(state: tauri::State<'_, AppState>) -> Result<DrainResult, String> {
    let mut client = state.ipc_client.lock().await;
    if !client.connected {
        return Ok(DrainResult::default());
    }

    // High-frequency polling: a short timeout prevents a hung connection from blocking the event stream (and avoids holding the shared client lock for long)
    let response = client
        .send_with_timeout("events.drain", json!({}), crate::ipc::client::IPC_QUICK_TIMEOUT)
        .await?;

    let success = response["data"]["success"].as_bool().unwrap_or(false);
    if !success {
        return Err(response["data"]["error"]
            .as_str()
            .unwrap_or("events.drain failed")
            .to_string());
    }

    let result = &response["data"]["result"];
    let events_arr = result["events"].as_array();
    let mut out = DrainResult {
        dropped: result["dropped"].as_u64().unwrap_or(0),
        remaining: result["remaining"].as_u64().unwrap_or(0),
        events: Vec::new(),
    };
    if let Some(arr) = events_arr {
        out.events.reserve(arr.len());
        for evt in arr {
            out.events.push(RuntimeEvent {
                method: evt["method"].as_str().unwrap_or("").to_string(),
                payload: evt["payload"].clone(),
                timestamp: evt["timestamp"].as_u64().unwrap_or(0),
            });
        }
    }
    Ok(out)
}
