from __future__ import annotations

from typing import Any, Callable, TypedDict

from .types import Rect

# Module function names match the engine registration names (direct
# snake_case injection; see createUIAutomationModule in misc_modules.cpp);
# the registered names contain no uppercase letters, so camelToSnake maps
# them back to themselves, hence no extra aliases. All lookup functions
# return None when the element is not found.


class UIElementInfo(TypedDict):
    """Element info returned by get_info() (a dict at runtime)."""

    name: str
    id: str
    className: str
    role: int
    text: str
    is_enabled: bool
    is_visible: bool
    has_focus: bool
    bounds: Rect


class UIElement(TypedDict):
    """UIA element handle: a dict at runtime, keyed by _handle plus snake_case
    method names, with every method value being a Callable."""

    _handle: int
    get_info: Callable[[], UIElementInfo]
    click: Callable[[], bool]
    right_click: Callable[[], bool]
    double_click: Callable[[], bool]
    focus: Callable[[], bool]
    get_value: Callable[[], str | None]
    set_value: Callable[[str], bool]
    get_children: Callable[[], list[UIElement]]
    get_parent: Callable[[], UIElement | None]
    expand: Callable[[], bool]
    collapse: Callable[[], bool]
    is_expanded: Callable[[], bool]
    is_visible: Callable[[], bool]
    is_enabled: Callable[[], bool]
    select: Callable[[], bool]
    get_selection: Callable[[], UIElement | None]
    is_checked: Callable[[], bool]
    set_checked: Callable[[bool], bool]


# ===== Root element retrieval =====

def from_foreground() -> UIElement | None: ...
def from_point(x: int, y: int) -> UIElement | None: ...
def from_window(hwnd: int) -> UIElement | None: ...

# ===== UI tree export =====

def tree(root: UIElement | None = None, maxDepth: int = 6) -> dict[str, Any] | None: ...

# ===== General lookups =====

def find_by_name(name: str) -> UIElement | None: ...
def find_by_id(id: str) -> UIElement | None: ...
def find_all_by_control_type(controlType: int) -> list[UIElement]: ...
def wait_for_name(name: str, timeout: int = ...) -> UIElement | None: ...

# ===== Specialized lookups =====

def find_button(name: str) -> UIElement | None: ...
def find_edit(name: str) -> UIElement | None: ...
def find_text(name: str) -> UIElement | None: ...
def find_check_box(name: str) -> UIElement | None: ...
def find_radio_button(name: str) -> UIElement | None: ...
def find_combo_box(name: str) -> UIElement | None: ...
def find_list(name: str) -> UIElement | None: ...
def find_list_item(name: str) -> UIElement | None: ...
def find_tree(name: str) -> UIElement | None: ...
def find_tree_item(name: str) -> UIElement | None: ...
def find_menu_item(name: str) -> UIElement | None: ...
def find_hyperlink(name: str) -> UIElement | None: ...
def find_image(name: str) -> UIElement | None: ...
def find_slider(name: str) -> UIElement | None: ...
def find_spinner(name: str) -> UIElement | None: ...
def find_progress_bar(name: str) -> UIElement | None: ...
def find_tab(name: str) -> UIElement | None: ...
def find_tab_item(name: str) -> UIElement | None: ...

# ===== Waiting =====
# Poll until the element appears or the timeout expires (default 3000ms);
# timed-out waits return None.

class UIASelector(TypedDict, total=False):
    """Selector for wait_for: name/text match as substrings; id/className/role
    match exactly."""

    name: str
    id: str
    className: str
    role: int
    text: str

def wait_for_id(id: str, timeout: int = ...) -> UIElement | None: ...
def wait_for_role(controlType: int, timeout: int = ...) -> UIElement | None: ...
def wait_for(selector: UIASelector, timeout: int = ...) -> UIElement | None: ...

# ===== Event listening =====
# Callbacks fire from a background thread; pass Python functions
# (thread-safe callables).

def on_property_changed(name: str, callback: Callable[[str, str], Any]) -> int: ...
def on_structure_changed(name: str, callback: Callable[[], Any]) -> int: ...
def remove_event_listener(listenerId: int) -> bool: ...
