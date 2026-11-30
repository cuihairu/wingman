from __future__ import annotations

def load(id: str) -> bool:
	"""Load the given profile as the active profile."""
def save(id: str) -> bool:
	"""Save the current state to the given profile."""
def get(id: str) -> tuple[str, str] | None:
	"""Look up a profile, returning (id, name); None if it does not exist."""
def get_active() -> tuple[str, str] | None:
	"""The currently active profile (camelCase form: getActive)."""
def set_active(id: str) -> bool:
	"""Switch the active profile (camelCase form: setActive)."""
def list() -> list[str]:
	"""All profile IDs."""
def find_by_window(title: str) -> tuple[str, str] | None:
	"""Match a profile by window title (camelCase form: findByWindow)."""
def set_profiles_directory(dir: str) -> bool:
	"""Set the profile storage directory (camelCase form: setProfilesDirectory)."""
def get_profiles_directory() -> str:
	"""The profile storage directory (camelCase form: getProfilesDirectory)."""
def scan() -> bool:
	"""Scan the storage directory to rebuild the profile list."""
def create_template(game_name: str) -> tuple[str, str] | None:
	"""Create a profile template from a game name (camelCase form: createTemplate)."""
def export_json(id: str) -> str:
	"""Export a profile as a JSON string (camelCase form: exportJson)."""
def import_json(json: str, id: str | None = ...) -> bool:
	"""Import a profile from JSON; if id is omitted, the one embedded in the
	content is used (camelCase form: importJson)."""
def export_package(id: str, output_path: str) -> bool:
	"""Export a profile as a distributable package (camelCase form: exportPackage)."""
def import_package(package_path: str) -> bool:
	"""Import a distributable package (camelCase form: importPackage)."""
def delete(id: str) -> bool:
	"""Delete a profile."""
