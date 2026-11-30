from __future__ import annotations

from typing import Protocol, runtime_checkable

# ========== Type Definitions ==========

# INI data type: {section: {key: value}}
IniData = dict[str, dict[str, str]]

# Section data type: {key: value}
IniSection = dict[str, str]

# ========== ini Module Functions ==========

def decode(content: str) -> IniData:
	"""
	Parse an INI-formatted string.

	Args:
		content: INI-formatted content

	Returns:
		Parsed data {section: {key: value}}

	Example:
		data = ini.decode('''
		[Server]
		host = localhost
		port = 8080

		[Database]
		host = db.example.com
		port = 5432
		''')
	"""
	...

def encode(data: IniData) -> str:
	"""
	Encode data as an INI-formatted string.

	Args:
		data: INI data {section: {key: value}}

	Returns:
		INI-formatted string

	Example:
		data = {
			"Server": {"host": "localhost", "port": "8080"},
			"Database": {"host": "db.example.com", "port": "5432"}
		}
		content = ini.encode(data)
	"""
	...

def get(data: IniData, section: str, key: str | None = ...) -> IniSection | str | None:
	"""
	Get a configuration value.

	Args:
		data: INI data
		section: Section name
		key: Key name (optional; when omitted, the whole section is returned)

	Returns:
		With key given: the value or None
		Without key: the whole section or None

	Example:
		# Get the whole section
		server = ini.get(data, "Server")

		# Get specific values
		host = ini.get(data, "Server", "host")
		port = ini.get(data, "Server", "port")
	"""
	...

def set(data: IniData, section: str, key: str, value: str) -> str:
	"""
	Set a configuration value.

	Args:
		data: INI data (mutated in place)
		section: Section name
		key: Key name
		value: New value

	Returns:
		The value that was set

	Example:
		ini.set(data, "Server", "host", "192.168.1.1")
		ini.set(data, "Server", "port", "9000")
	"""
	...

def delete(data: IniData, section: str, key: str | None = ...) -> bool:
	"""
	Delete configuration.

	Args:
		data: INI data (mutated in place)
		section: Section name
		key: Key name (optional; when omitted, the whole section is deleted)

	Returns:
		Whether deletion succeeded

	Example:
		# Delete the whole section
		ini.delete(data, "OldSection")

		# Delete a specific key
		ini.delete(data, "Server", "debug")
	"""
	...

def has_section(data: IniData, section: str) -> bool:
	"""
	Check whether a section exists.

	Args:
		data: INI data
		section: Section name

	Returns:
		Whether it exists

	Example:
		if ini.has_section(data, "Server"):
			print("Server configuration exists")
	"""
	...

def has_key(data: IniData, section: str, key: str) -> bool:
	"""
	Check whether a key exists.

	Args:
		data: INI data
		section: Section name
		key: Key name

	Returns:
		Whether it exists

	Example:
		if ini.has_key(data, "Server", "host"):
			print("Server host is configured")
	"""
	...

def sections(data: IniData) -> list[str]:
	"""
	Get all section names.

	Args:
		data: INI data

	Returns:
		List of section names

	Example:
		for section in ini.sections(data):
			print(f"Section: {section}")
	"""
	...

def keys(data: IniData, section: str) -> list[str]:
	"""
	Get all key names in a section.

	Args:
		data: INI data
		section: Section name

	Returns:
		List of key names

	Example:
		for key in ini.keys(data, "Server"):
			value = ini.get(data, "Server", key)
			print(f"{key} = {value}")
	"""
	...

def merge(base: IniData, override: IniData) -> IniData:
	"""
	Merge two INI datasets.

	Args:
		base: Base data
		override: Overriding data

	Returns:
		Merged data

	Example:
		# Merge user configuration over defaults
		config = ini.merge(default_config, user_config)
	"""
	...
