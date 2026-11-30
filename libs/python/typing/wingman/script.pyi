from __future__ import annotations

from typing import Any, TypedDict

class ScriptStats(TypedDict, total=False):
	runCount: int
	successCount: int
	failCount: int
	lastDurationMs: int
	totalDurationMs: int
	lastRunAt: int

def list() -> list[dict[str, Any]]:
	"""Info for all scripts [{name, path, state, language, lastError?}]."""
def get_stats(name: str) -> ScriptStats | None:
	"""Execution statistics (accumulated in-process): runCount is counted as
	soon as a run starts (including timeout/stop/superseded); stop counts as
	neither success nor failure; failures include execution failures,
	timeouts, and thread start failures; lastDurationMs/totalDurationMs are
	accumulated only for runs that reached a success/failure terminal state;
	lastRunAt is the most recent start time (epoch ms). Unknown names return
	None (camelCase form: getStats)."""
def get_state(name: str) -> str:
	"""Script state string; unknown names return "unknown" (camelCase form: getState)."""
def is_running(name: str) -> bool:
	"""Whether the script is running (camelCase form: isRunning)."""
def has(name: str) -> bool:
	"""Whether the script is registered."""
def reload(name: str) -> bool:
	"""Reload the script."""
def run(name: str) -> bool:
	"""Run the script."""
def stop(name: str) -> bool:
	"""Stop the script."""
def set_env(name: str, key: str, value: str) -> bool:
	"""Set an environment variable (currently global; the name parameter is
	kept for call-shape compatibility; camelCase form: setEnv)."""
def get_env(name: str, key: str) -> str:
	"""Read an environment variable; unset keys return an empty string (camelCase form: getEnv)."""
def set_config(key: str, value: str) -> bool:
	"""Set a global configuration value (camelCase form: setConfig)."""
def get_config(key: str) -> str:
	"""Read a global configuration value; unset keys return an empty string (camelCase form: getConfig)."""
def set_hot_reload(enabled: bool) -> bool:
	"""Toggle script hot reload (camelCase form: setHotReload)."""
def load(name: str, path: str, config: dict[str, Any] | None = ...) -> bool:
	"""Register a script file; config carries autoReload/sandboxed/timeoutMs."""
