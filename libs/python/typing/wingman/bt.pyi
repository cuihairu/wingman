from __future__ import annotations

from typing import Any, Callable

def create(name: str) -> bool:
	"""Create a behavior tree."""
def tick(name: str) -> str:
	"""Drive one tick of the tree, returning the node status string."""
def remove(name: str) -> None:
	"""Delete the behavior tree."""
def sequence(name: str | None = ...) -> int:
	"""Sequence node, returning a node handle."""
def selector(name: str | None = ...) -> int:
	"""Selector node, returning a node handle."""
def parallel(name: str | None = ..., policy: str | None = ...) -> int:
	"""Parallel node; policy is the success/failure policy, returning a node handle."""
def wait(milliseconds: int) -> int:
	"""Wait node, returning a node handle."""
def inverter(child_handle: int) -> int:
	"""Invert the child node's result, returning a decorator node handle."""
def repeat(child_handle: int, count: int | None = ...) -> int:
	"""Repeat the child node; omitted count repeats forever, returning a decorator node handle."""
def add_child(parent_handle: int, child_handle: int) -> bool:
	"""Attach a child node (camelCase form: addChild)."""
def condition(name: str, callback: Callable[[], bool]) -> int:
	"""Condition leaf node; success when callback returns a truthy value, returning a node handle."""
def action(name: str, callback: Callable[[], str]) -> int:
	"""Action leaf node; callback returns a status string, returning a node handle."""
def set_root(tree_name: str, node_handle: int) -> bool:
	"""Set the tree's root node (camelCase form: setRoot)."""
