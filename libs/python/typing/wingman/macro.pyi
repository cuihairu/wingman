from __future__ import annotations

from typing import Any

def start() -> bool:
	"""Start recording; returns whether recording is now active."""
def stop() -> bool:
	"""Stop recording."""
def pause() -> bool:
	"""Pause recording."""
def resume() -> bool:
	"""Resume recording."""
def clear() -> bool:
	"""Clear the recorded event sequence."""
def is_recording() -> bool:
	"""Whether recording is in progress (camelCase form: isRecording)."""
def is_paused() -> bool:
	"""Whether recording is paused (camelCase form: isPaused)."""
def get_event_count() -> int:
	"""Number of recorded events (camelCase form: getEventCount)."""
def save_to_lua(path: str) -> bool:
	"""Export as an executable Lua script (camelCase form: saveToLua)."""
def save_to_json(path: str) -> bool:
	"""Export as structured JSON (camelCase form: saveToJSON)."""
def load_from_json(path: str) -> bool:
	"""Load the event sequence from a JSON file (camelCase form: loadFromJSON)."""
def playback(speed: int = ..., repeat: int = ...) -> bool:
	"""Play back; speed is a percentage (100 = original speed), repeat the count."""
def status() -> dict[str, Any]:
	"""{recording: bool, paused: bool, eventCount: int}."""
