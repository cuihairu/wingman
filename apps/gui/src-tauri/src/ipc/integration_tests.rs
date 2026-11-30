//! Cross-language integration tests for GUI↔Runtime local IPC (Linux UDS).
//!
//! Each case spawns a real C++ runtime subprocess (`wingman-agent start --standalone`,
//! with the socket path injected via `XDG_RUNTIME_DIR` pointing to a temp directory), then uses
//! a real [`IpcClient`] over the UDS framing protocol (u32 LE length + JSON envelope) for
//! end-to-end assertions — covering the Rust client's frame read/write, the only part of the
//! full chain without cross-language coverage.
//!
//! If the runtime binary is missing, print `SKIP:` and skip (the CI Linux job does not build
//! the runtime, which is expected; locally run
//! `cmake --build build-runtime --target wingman-agent` first, or set
//! `WINGMAN_AGENT_BIN` to the built artifact).
//!
//! Protocol contract: docs/protocols.md ① Local IPC; responses are always
//! `{"type":"response","id":<envelope number/string from payload>,"data":{...}}`:
//! when the handler result has no `success`, data = `{success:true, result:{...}}`;
//! when the handler supplies `success` itself there is no `result` key; unknown methods
//! yield `{success:false, error}`.

use super::client::{IpcClient, IPC_QUICK_TIMEOUT};
use serde_json::{json, Value};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// Total budget for waiting until the runtime socket is connectable (subprocess startup + bind/listen).
const CONNECT_DEADLINE: Duration = Duration::from_secs(15);
/// Window for polling events.drain for the connection event.
const EVENT_WAIT: Duration = Duration::from_secs(3);
/// Connection retry / event poll interval.
const RETRY_INTERVAL: Duration = Duration::from_millis(200);

/// Test-only temp directory (stdlib has no tempdir; lifecycle managed manually, same as TempRoot in script_files.rs).
struct TempDir(PathBuf);

impl TempDir {
    fn new() -> Self {
        static SEQ: AtomicU64 = AtomicU64::new(0);
        let unique = format!(
            "wingman_gui_ipc_test_{}_{}",
            std::process::id(),
            SEQ.fetch_add(1, Ordering::Relaxed)
        );
        let path = std::env::temp_dir().join(unique);
        std::fs::create_dir_all(&path).expect("create temp dir");
        TempDir(path)
    }

    fn path(&self) -> &Path {
        &self.0
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        // The socket file is cleaned up with the directory; runtime startup also unlinks stale sockets
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// A real runtime subprocess plus its own temp directory and socket path.
struct RuntimeHandle {
    child: std::process::Child,
    socket_path: PathBuf,
    _temp: TempDir,
    /// Merged stdout+stderr of the subprocess, used for diagnostics if startup fails.
    output: Arc<Mutex<String>>,
    reaped: bool,
}

/// Collect subprocess output into a shared buffer (spdlog logs are small; reading chunk by chunk has no deadlock risk).
fn spawn_output_drain<R: Read + Send + 'static>(mut reader: R, sink: Arc<Mutex<String>>) {
    std::thread::spawn(move || {
        let mut buf = [0u8; 4096];
        loop {
            match reader.read(&mut buf) {
                Ok(0) | Err(_) => break,
                Ok(n) => {
                    if let Ok(mut s) = sink.lock() {
                        s.push_str(&String::from_utf8_lossy(&buf[..n]));
                    }
                }
            }
        }
    });
}

impl RuntimeHandle {
    fn resolve_binary() -> Option<PathBuf> {
        if let Ok(path) = std::env::var("WINGMAN_AGENT_BIN") {
            let p = PathBuf::from(path);
            if p.is_file() {
                return Some(p);
            }
        }
        // Default to the build-runtime artifact at the repo root (three levels up from src-tauri)
        let p = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../../build-runtime/apps/agent/wingman-agent");
        p.is_file().then_some(p)
    }

    /// Spawn `wingman-agent start --standalone`; XDG_RUNTIME_DIR is injected into the child only,
    /// without changing the test process's global env (the Rust client passes an absolute socket path and does not rely on env).
    fn spawn() -> Result<Self, String> {
        let binary = Self::resolve_binary().ok_or_else(|| {
            "runtime binary not found (build: cmake --build build-runtime \
             --target wingman-agent, or set WINGMAN_AGENT_BIN)"
                .to_string()
        })?;
        let temp = TempDir::new();
        let socket_path = temp.path().join("wingman.sock");

        let mut child = std::process::Command::new(&binary)
            .args(["start", "--standalone"])
            .env("XDG_RUNTIME_DIR", temp.path())
            .stdout(std::process::Stdio::piped())
            .stderr(std::process::Stdio::piped())
            .spawn()
            .map_err(|e| format!("failed to spawn {}: {}", binary.display(), e))?;

        let output = Arc::new(Mutex::new(String::new()));
        if let Some(out) = child.stdout.take() {
            spawn_output_drain(out, Arc::clone(&output));
        }
        if let Some(err) = child.stderr.take() {
            spawn_output_drain(err, Arc::clone(&output));
        }

        Ok(RuntimeHandle {
            child,
            socket_path,
            _temp: temp,
            output,
            reaped: false,
        })
    }

    fn output_snapshot(&self) -> String {
        self.output.lock().map(|s| s.clone()).unwrap_or_default()
    }

    /// Wait until ready and return a connected client. Readiness reuses the real IpcClient's retry-connect
    /// logic — the server handles a single client (it closes the listen fd after accept), so any probe
    /// connection would take the only slot and trigger a disconnect/re-listen cycle. A binary that exists
    /// but fails to start is a problem in the code under test: fail, do not skip.
    async fn connect_client(&mut self) -> Result<IpcClient, String> {
        let deadline = Instant::now() + CONNECT_DEADLINE;
        let mut last_err = String::new();
        while Instant::now() < deadline {
            if let Ok(Some(status)) = self.child.try_wait() {
                return Err(format!(
                    "runtime exited early (status: {}):\n{}",
                    status,
                    self.output_snapshot()
                ));
            }
            let mut client = IpcClient::new(self.socket_path.to_string_lossy().into_owned());
            match client.connect().await {
                Ok(()) => return Ok(client),
                Err(e) => {
                    last_err = e;
                    tokio::time::sleep(RETRY_INTERVAL).await;
                }
            }
        }
        Err(format!(
            "runtime socket not connectable within {:?} (last error: {}):\n{}",
            CONNECT_DEADLINE,
            last_err,
            self.output_snapshot()
        ))
    }

    /// SIGKILL + reap (idempotent). No libc SIGTERM just for this; the socket file is covered by TempDir.
    fn terminate(&mut self) {
        if self.reaped {
            return;
        }
        self.reaped = true;
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

impl Drop for RuntimeHandle {
    fn drop(&mut self) {
        self.terminate();
    }
}

/// Assert that a dispatcher response has `data.success == true` and return the `data` object
/// (`result` may be absent — handlers that supply `success` themselves, e.g. trigger.remove).
fn expect_ok<'a>(payload: &'a Value, what: &str) -> &'a Value {
    let data = payload
        .get("data")
        .unwrap_or_else(|| panic!("{what}: response missing data: {payload}"));
    assert_eq!(
        data.get("success").and_then(Value::as_bool),
        Some(true),
        "{what}: expected success, got: {payload}"
    );
    data
}

fn result_of<'a>(data: &'a Value, what: &str) -> &'a Value {
    data.get("result")
        .unwrap_or_else(|| panic!("{what}: response missing result: {data}"))
}

/// Per-event assertion: method matches and payload.state == "connected".
fn is_client_connected_event(event: &Value) -> bool {
    event.get("method").and_then(Value::as_str) == Some("connection.ipc_client")
        && event
            .get("payload")
            .and_then(|p| p.get("state"))
            .and_then(Value::as_str)
            == Some("connected")
}

// ---------------------------------------------------------------------------
// Test cases: each test gets its own subprocess and temp dir (independent under the single-client constraint, so they can run in parallel).
// ---------------------------------------------------------------------------

#[tokio::test]
async fn status_roundtrip_reports_runtime_fields() {
    let mut rt = match RuntimeHandle::spawn() {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("SKIP: {e}");
            return;
        }
    };
    let mut client = rt.connect_client().await.expect("connect to runtime");

    let payload = client
        .send("system.getStatus", json!({}))
        .await
        .expect("system.getStatus round-trip over UDS");

    let result = result_of(expect_ok(&payload, "system.getStatus"), "system.getStatus");
    assert_eq!(
        result.get("server").and_then(Value::as_str),
        Some("wingman")
    );
    assert!(result
        .get("version")
        .and_then(Value::as_str)
        .is_some_and(|v| !v.is_empty()));
    assert!(result.get("uptime").is_some());
    // --standalone forces the remote link off
    assert_eq!(
        result.get("remoteConnected").and_then(Value::as_bool),
        Some(false)
    );
    assert_eq!(
        result.get("remoteState").and_then(Value::as_str),
        Some("disabled")
    );
    // This test's client is connected (diagnostic flag from the runtime's perspective)
    assert_eq!(
        result.get("ipcClientConnected").and_then(Value::as_bool),
        Some(true)
    );

    rt.terminate();
}

#[tokio::test]
async fn connection_event_reachable_via_events_drain() {
    let mut rt = match RuntimeHandle::spawn() {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("SKIP: {e}");
            return;
        }
    };
    let mut client = rt.connect_client().await.expect("connect to runtime");

    // connection.ipc_client is queued as soon as listen succeeds, before accept;
    // poll-drain covers the timing window, with no hard assertion on the first drain.
    let deadline = Instant::now() + EVENT_WAIT;
    let mut drained: Vec<Value> = Vec::new();
    let found = loop {
        let payload = client
            .send_with_timeout("events.drain", json!({}), IPC_QUICK_TIMEOUT)
            .await
            .expect("events.drain");
        let result = result_of(expect_ok(&payload, "events.drain"), "events.drain");
        let events = result
            .get("events")
            .and_then(Value::as_array)
            .expect("events array")
            .clone();
        let hit = events.iter().any(is_client_connected_event);
        drained.extend(events);
        if hit {
            break true;
        }
        if Instant::now() >= deadline {
            break false;
        }
        tokio::time::sleep(RETRY_INTERVAL).await;
    };
    assert!(
        found,
        "expected connection.ipc_client connected event, drained: {drained:?}"
    );

    // The drain clears the buffer: remaining then goes to zero, a second drain has no events, and the dropped count is present
    let payload = client
        .send_with_timeout("events.drain", json!({}), IPC_QUICK_TIMEOUT)
        .await
        .expect("second events.drain");
    let result = result_of(expect_ok(&payload, "second events.drain"), "second drain").clone();
    assert_eq!(
        result.get("remaining").and_then(Value::as_u64),
        Some(0),
        "buffer should be empty after drain: {result}"
    );
    assert_eq!(
        result.get("events").and_then(Value::as_array).map(Vec::len),
        Some(0)
    );
    assert!(result.get("dropped").and_then(Value::as_u64).is_some());

    rt.terminate();
}

#[tokio::test]
async fn unknown_method_returns_error_envelope() {
    let mut rt = match RuntimeHandle::spawn() {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("SKIP: {e}");
            return;
        }
    };
    let mut client = rt.connect_client().await.expect("connect to runtime");

    let payload = client
        .send("definitely.not.a.method", json!({}))
        .await
        .expect("unknown method must still return an error envelope");

    let data = payload
        .get("data")
        .unwrap_or_else(|| panic!("response missing data: {payload}"));
    assert_eq!(data.get("success").and_then(Value::as_bool), Some(false));
    let error = data
        .get("error")
        .and_then(Value::as_str)
        .expect("error text");
    assert!(
        error.contains("Unknown method: definitely.not.a.method"),
        "unexpected error text: {error}"
    );
    // Error responses do not break the link: the client stays connected and later requests work
    assert!(client.connected);
    let payload = client
        .send("system.getStatus", json!({}))
        .await
        .expect("getStatus after unknown-method error");
    assert_eq!(
        result_of(expect_ok(&payload, "getStatus after error"), "status")
            .get("server")
            .and_then(Value::as_str),
        Some("wingman")
    );

    rt.terminate();
}

#[tokio::test]
async fn trigger_add_list_remove_roundtrip() {
    let mut rt = match RuntimeHandle::spawn() {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("SKIP: {e}");
            return;
        }
    };
    let mut client = rt.connect_client().await.expect("connect to runtime");

    // TimeElapsed condition + Log action: zero platform dependencies (works without Lua or X)
    let config = json!({
        "name": "ipc-e2e-trigger",
        "condition": { "type": "TimeElapsed", "interval": 60000 },
        "actions": [ { "type": "Log", "value": "ping" } ]
    });

    let payload = client
        .send("trigger.add", json!({ "config": config }))
        .await
        .expect("trigger.add");
    let added_id = result_of(expect_ok(&payload, "trigger.add"), "trigger.add")
        .get("id")
        .and_then(Value::as_str)
        .expect("string trigger id")
        .to_string();

    let payload = client
        .send("trigger.list", json!({}))
        .await
        .expect("trigger.list");
    let triggers = result_of(expect_ok(&payload, "trigger.list"), "trigger.list")
        .get("triggers")
        .and_then(Value::as_array)
        .expect("triggers array")
        .clone();
    let listed = triggers
        .iter()
        .find(|t| t.get("id").and_then(Value::as_str) == Some(added_id.as_str()))
        .unwrap_or_else(|| panic!("added trigger {added_id} not listed back: {triggers:?}"));
    assert_eq!(
        listed.get("name").and_then(Value::as_str),
        Some("ipc-e2e-trigger")
    );

    // trigger.remove's handler supplies `success` itself: the response has no result key
    let payload = client
        .send("trigger.remove", json!({ "id": added_id }))
        .await
        .expect("trigger.remove");
    let data = expect_ok(&payload, "trigger.remove");
    assert!(
        data.get("result").is_none(),
        "remove response should carry no result: {payload}"
    );

    let payload = client
        .send("trigger.list", json!({}))
        .await
        .expect("trigger.list after remove");
    let triggers = result_of(
        expect_ok(&payload, "trigger.list after remove"),
        "trigger.list",
    )
    .get("triggers")
    .and_then(Value::as_array)
    .expect("triggers array");
    assert!(
        triggers.is_empty(),
        "expected empty list, got: {triggers:?}"
    );

    rt.terminate();
}

#[tokio::test]
async fn runtime_death_breaks_subsequent_requests() {
    let mut rt = match RuntimeHandle::spawn() {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("SKIP: {e}");
            return;
        }
    };
    let mut client = rt.connect_client().await.expect("connect to runtime");

    let payload = client
        .send("system.getStatus", json!({}))
        .await
        .expect("getStatus before kill");
    expect_ok(&payload, "getStatus before kill");

    // Kill the runtime: later requests get EPIPE on write / EOF on read (Rust std ignores SIGPIPE, so the test process won't crash)
    rt.terminate();

    let outcome = client.send("system.getStatus", json!({})).await;
    assert!(
        outcome.is_err(),
        "request after runtime death must fail, got: {outcome:?}"
    );
    assert!(
        !client.connected,
        "client must mark itself disconnected after IO failure"
    );
}
