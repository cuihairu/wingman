from __future__ import annotations

from typing import Any, Callable

TimerCallback = Callable[[], Any]

def after(ms: int, callback: TimerCallback) -> int:
    """One-shot timer: fires callback once on the timer thread after ms milliseconds, returning timerId."""
def set_timeout(ms: int, callback: TimerCallback) -> int:
    """JS-style alias of after (camelCase form: setTimeout)."""
def every(ms: int, callback: TimerCallback) -> int:
    """Periodic timer: fires callback every ms milliseconds until clear_timer/clear_all."""
def set_interval(ms: int, callback: TimerCallback) -> int:
    """JS-style alias of every (camelCase form: setInterval)."""
def clear_timer(timerId: int) -> bool:
    """Cancel a one-shot or periodic timer; returns False if it has already fired or does not exist (camelCase form: clearTimer)."""
def cancel(timerId: int) -> bool:
    """Alias of clear_timer."""
def clear_timeout(timerId: int) -> bool:
    """JS-style alias of clear_timer (camelCase form: clearTimeout)."""
def clear_interval(timerId: int) -> bool:
    """JS-style alias of clear_timer (camelCase form: clearInterval)."""
def exists(timerId: int) -> bool:
    """Check whether the timer is still pending."""
def count() -> int:
    """Number of timers currently pending."""
def clear_all() -> int:
    """Clear all pending timers and return the number cleared (camelCase form: clearAll)."""
def sleep(ms: int) -> None:
    """Block the current script thread synchronously for ms milliseconds (negative values are treated as 0)."""
