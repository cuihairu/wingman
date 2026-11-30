from __future__ import annotations

from typing import Any, Callable

# Global hotkeys: callbacks fire from the HotkeyManager background polling
# thread; pass Python functions (thread-safe callables; Lua callables are
# rejected and return id=0).

HotkeyCallback = Callable[[], Any]


def register(combo: str, callback: HotkeyCallback) -> int: ...
def unregister(id: int) -> bool: ...
