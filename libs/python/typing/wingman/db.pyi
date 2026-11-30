from __future__ import annotations

from typing import Protocol, runtime_checkable, Callable

# ========== Type Definitions ==========

class Connection:
	"""Database connection object (not instantiated directly; obtain via db.open())."""
	pass

class Table:
	"""Table handle (not instantiated directly; obtain via db.table())."""
	pass

class Query:
	"""Query builder object (obtained via table.where())."""
	pass

# Type aliases
Row = dict[str, str]
Rows = list[Row]
Params = list[str]
Schema = dict[str, str]
TransactionCallback = Callable[[], None]

# ========== db Module Functions ==========

def open(name: str) -> Connection:
	"""
	Open a database connection.

	Args:
		name: Database name (preset names such as "local", "cache") or ":memory:"

	Returns:
		Database connection object

	Example:
		conn = db.open("local")
		mem_conn = db.open(":memory:")
	"""
	...

def execute(conn: Connection, sql: str, params: Params | None = ...) -> bool:
	"""
	Execute an SQL statement (no rows returned).

	Args:
		conn: Database connection object
		sql: SQL statement, using ? as the parameter placeholder
		params: Parameter list

	Returns:
		Whether execution succeeded

	Example:
		db.execute(conn, "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT)")
		db.execute(conn, "INSERT INTO users (name) VALUES (?)", ["Alice"])
	"""
	...

def query(conn: Connection, sql: str, params: Params | None = ..., max_rows: int = ...) -> Rows:
	"""
	Run an SQL query (returns multiple rows).

	Args:
		conn: Database connection object
		sql: SQL statement, using ? as the parameter placeholder
		params: Parameter list
		max_rows: Maximum number of rows to return (default 1000)

	Returns:
		Query results (list of dictionaries)

	Example:
		rows = db.query(conn, "SELECT * FROM users WHERE age > ?", [20])
		for row in rows:
			print(row["name"])
	"""
	...

def scalar(conn: Connection, sql: str, params: Params | None = ...) -> str:
	"""
	Query a single value (scalar).

	Args:
		conn: Database connection object
		sql: SQL statement, using ? as the parameter placeholder
		params: Parameter list

	Returns:
		Query result (first row, first column)

	Example:
		count = db.scalar(conn, "SELECT COUNT(*) FROM users")
	"""
	...

def transaction(conn: Connection, callback: Callable[[Connection], None]) -> bool:
	"""
	Execute a transaction.

	Args:
		conn: Database connection object
		callback: Transaction callback

	Returns:
		Whether the transaction succeeded

	Example:
		def tx(conn):
			db.execute(conn, "INSERT INTO users (name) VALUES (?)", ["Alice"])
			db.execute(conn, "INSERT INTO users (name) VALUES (?)", ["Bob"])

		db.transaction(conn, tx)
	"""
	...

def last_insert_id(conn: Connection) -> int:
	"""
	Get the row ID of the last insert.

	Args:
		conn: Database connection object

	Returns:
		Row ID of the last insert

	Example:
		db.execute(conn, "INSERT INTO users (name) VALUES (?)", ["Alice"])
		id = db.last_insert_id(conn)
	"""
	...

def changes(conn: Connection) -> int:
	"""
	Get the number of affected rows.

	Args:
		conn: Database connection object

	Returns:
		Number of affected rows

	Example:
		db.execute(conn, "UPDATE users SET age = 30 WHERE name = ?", ["Alice"])
		num = db.changes(conn)
	"""
	...

def close(conn: Connection) -> bool:
	"""
	Close a database connection.

	Args:
		conn: Database connection object

	Returns:
		Whether the connection was closed successfully

	Example:
		db.close(conn)
	"""
	...

def table(conn: Connection, table_name: str) -> Table:
	"""
	Create a table helper.

	Args:
		conn: Database connection object
		table_name: Table name

	Returns:
		Table object

	Example:
		users = db.table(conn, "users")
	"""
	...

# ========== Table Methods ==========

def table_create(table: Table, schema: Schema) -> bool:
	"""
	Create a table.

	Args:
		table: Table object
		schema: Table schema definition {field name: type definition}

	Returns:
		Whether creation succeeded

	Example:
		db.table_create(users, {
			"id": "INTEGER PRIMARY KEY",
			"name": "TEXT NOT NULL",
			"age": "INTEGER"
		})
	"""
	...

def table_insert(table: Table, row: Row) -> bool:
	"""
	Insert a row.

	Args:
		table: Table object
		row: Row data {field name: value}

	Returns:
		Whether insertion succeeded

	Example:
		db.table_insert(users, {"name": "Alice", "age": "25"})
	"""
	...

def table_get(table: Table, id: str) -> Row | None:
	"""
	Look up a row by ID.

	Args:
		table: Table object
		id: ID value

	Returns:
		Query result or None

	Example:
		user = db.table_get(users, "1")
	"""
	...

def table_where(table: Table, field: str, op: str, value: str) -> Query:
	"""
	Build a query.

	Args:
		table: Table object
		field: Field name
		op: Operator (=, !=, >, >=, <, <=, like, in)
		value: Value

	Returns:
		Query builder object

	Example:
		query = db.table_where(users, "age", ">", "20")
	"""
	...

def table_all(table: Table) -> Rows:
	"""
	Get all rows (with a default limit).

	Args:
		table: Table object

	Returns:
		All rows (at most 1000)

	Example:
		rows = db.table_all(users)
	"""
	...

def table_count(table: Table) -> int:
	"""
	Count rows.

	Args:
		table: Table object

	Returns:
		Number of rows

	Example:
		count = db.table_count(users)
	"""
	...

def table_close(table: Table) -> bool:
	"""
	Close a table helper.

	Args:
		table: Table object

	Returns:
		Whether the helper was closed successfully

	Example:
		db.table_close(users)
	"""
	...

# ========== Query Methods ==========

def query_all(query: Query) -> Rows:
	"""
	Get all results.

	Args:
		query: Query builder object

	Returns:
		Query results

	Example:
		rows = db.query_all(query)
	"""
	...

def query_first(query: Query) -> Row | None:
	"""
	Get a single row.

	Args:
		query: Query builder object

	Returns:
		First row or None

	Example:
		row = db.query_first(query)
	"""
	...

def query_count(query: Query) -> int:
	"""
	Count rows.

	Args:
		query: Query builder object

	Returns:
		Number of rows

	Example:
		count = db.query_count(query)
	"""
	...

def query_update(query: Query, row: Row) -> bool:
	"""
	Update matching rows.

	Args:
		query: Query builder object
		row: Update data

	Returns:
		Whether the update succeeded

	Example:
		db.query_update(query, {"age": "26"})
	"""
	...

def query_delete(query: Query) -> int:
	"""
	Delete matching rows.

	Args:
		query: Query builder object

	Returns:
		Number of deleted rows

	Example:
		count = db.query_delete(query)
	"""
	...

def query_limit(query: Query, n: int) -> Query:
	"""
	Limit the number of rows.

	Args:
		query: Query builder object
		n: Number of rows

	Returns:
		Query builder object (supports chaining)

	Example:
		query = db.query_limit(query, 10)
	"""
	...

def query_order_by(query: Query, field: str, direction: str = ...) -> Query:
	"""
	Sort results.

	Args:
		query: Query builder object
		field: Field name
		direction: Sort direction (asc, desc)

	Returns:
		Query builder object (supports chaining)

	Example:
		query = db.query_order_by(query, "id", "desc")
	"""
	...

def query_close(query: Query) -> bool:
	"""
	Close a query builder.

	Args:
		query: Query builder object

	Returns:
		Whether the builder was closed successfully

	Example:
		db.query_close(query)
	"""
	...
