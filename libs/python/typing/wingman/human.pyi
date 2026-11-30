from __future__ import annotations

from typing import Any

def mouse_move(x: int, y: int, duration: int = ...) -> None: ...
def mouse_click(x: int, y: int) -> None: ...
def mouse_right_click(x: int, y: int) -> None:
	"""Right-click (camelCase form: mouse_rightClick)."""
def mouse_double_click(x: int, y: int) -> None:
	"""Double-click (camelCase form: mouse_doubleClick)."""
def mouse_drag(from_x: int, from_y: int, to_x: int, to_y: int) -> None: ...
def mouse_scroll(x: int, y: int, delta: int = ...) -> None: ...
def keyboard_press(vk_code: int) -> None: ...
def keyboard_down(vk_code: int) -> None: ...
def keyboard_up(vk_code: int) -> None: ...
def keyboard_type(text: str, random_case: bool = ...) -> None: ...
def get_config() -> dict[str, Any]:
	"""{delay_min, delay_max, move_speed, typing_variance} (camelCase form: getConfig)."""
def set_config(key: str, value: Any) -> None:
	"""Set a single config entry by key (camelCase form: setConfig)."""
def set_delay_range(min: int, max: int) -> None:
	"""Random delay range between operations (camelCase form: setDelayRange)."""
def set_move_speed(speed: float) -> None:
	"""Mouse movement speed factor (camelCase form: setMoveSpeed)."""
def set_typing_variance(variance: float) -> None:
	"""Typing rhythm variance (camelCase form: setTypingVariance)."""
def random_delay(min: int | None = ..., max: int | None = ...) -> None:
	"""Random delay; falls back to the configured range when omitted (camelCase form: randomDelay)."""
def natural_type(text: str) -> None:
	"""Human-like typing (camelCase form: naturalType)."""
def move_mouse(x1: int, y1: int, x2: int, y2: int, duration: int | None = ...) -> None:
	"""Human-like mouse movement (camelCase form: moveMouse)."""
def natural_click(x: int, y: int) -> None:
	"""Human-like click with random offset and delay (camelCase form: naturalClick; requires a VISION build for screen capture)"""
