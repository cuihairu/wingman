#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <memory>
#include <mutex>
#include <filesystem>

#ifdef WINGMAN_HAS_SQLITE
#include <sqlite3.h>
#endif

namespace wingman {
namespace script {
namespace modules {

// ========== Forward Declarations ==========
class DbConnection;
class DbTable;
class QueryBuilder;

// ========== Type Aliases ==========
using Row = std::unordered_map<std::string, std::string>;
using Rows = std::vector<Row>;
using Params = std::vector<std::string>;
using Schema = std::unordered_map<std::string, std::string>;
using TransactionCallback = std::function<void(DbConnection&)>;

// ========== Constants ==========
constexpr size_t kDefaultMaxRows = 1000;
constexpr size_t kMaxAllowedRows = 10000;

// ========== DbConnection Class ==========
/**
 * DbConnection - thread-safe SQLite database connection
 *
 * Design constraints:
 * 1. Only databases inside the runtime-managed directory or :memory: may be opened
 * 2. Each connection serializes sqlite3 calls with its internal mutex
 * 3. Statements are finalized with RAII
 * 4. Connections are closed with RAII
 * 5. Transactions may not be nested
 */
class DbConnection {
public:
	/**
	 * Constructor
	 * @param name database name or ":memory:"
	 * @param dataDir data directory path (used for path restriction)
	 */
	explicit DbConnection(const std::string& name, const std::string& dataDir);

	/**
	 * Destructor - closes the connection automatically
	 */
	~DbConnection();

	// Copying and moving are forbidden
	DbConnection(const DbConnection&) = delete;
	DbConnection& operator=(const DbConnection&) = delete;
	DbConnection(DbConnection&&) = delete;
	DbConnection& operator=(DbConnection&&) = delete;

	/**
	 * Execute an SQL statement (no results returned)
	 * @param sql SQL statement, using ? as the parameter placeholder
	 * @param params parameter list
	 * @return whether the operation succeeded
	 */
	bool execute(const std::string& sql, const Params& params = {});

	/**
	 * Query with an SQL statement (returns multiple rows)
	 * @param sql SQL statement, using ? as the parameter placeholder
	 * @param params parameter list
	 * @param maxRows maximum number of rows to return (defaults to kDefaultMaxRows)
	 * @return query results
	 */
	Rows query(const std::string& sql, const Params& params = {}, size_t maxRows = kDefaultMaxRows);

	/**
	 * Query a single value (scalar)
	 * @param sql SQL statement, using ? as the parameter placeholder
	 * @param params parameter list
	 * @return query result (first row, first column)
	 */
	std::string scalar(const std::string& sql, const Params& params = {});

	/**
	 * Execute a transaction
	 * @param callback transaction callback
	 * @return whether the operation succeeded
	 */
	bool transaction(TransactionCallback callback);

	/**
	 * Get the row ID of the last insert
	 */
	int64_t lastInsertId() const;

	/**
	 * Get the number of affected rows
	 */
	int changes() const;

	/**
	 * Check whether the connection is valid
	 */
	bool isValid() const;

	/**
	 * Close the connection
	 */
	void close();

	/**
	 * Get the database path
	 */
	const std::string& getPath() const { return m_path; }

	/**
	 * Get the database name
	 */
	const std::string& getName() const { return m_name; }

private:
#ifdef WINGMAN_HAS_SQLITE
	/**
	 * Resolve the database path
	 * @param name database name or ":memory:"
	 * @param dataDir data directory
	 * @return actual file path or ":memory:"
	 */
	static std::string resolvePath(const std::string& name, const std::string& dataDir);

	/**
	 * Verify whether a path is allowed
	 * @param path path
	 * @param dataDir data directory
	 * @return whether the path is allowed
	 */
	static bool isPathAllowed(const std::string& path, const std::string& dataDir);

	/**
	 * RAII wrapper for a statement
	 */
	class Stmt {
	public:
		explicit Stmt(sqlite3_stmt* stmt);
		~Stmt();

		Stmt(const Stmt&) = delete;
		Stmt& operator=(const Stmt&) = delete;
		// No move semantics: prepare() returns a prvalue and relies on C++17 mandatory copy elision,
		// Stmt is never stored as a member or container element, and move construction/assignment has no reachable callers

		sqlite3_stmt* get() const { return m_stmt; }
		explicit operator bool() const { return m_stmt != nullptr; }

	private:
		sqlite3_stmt* m_stmt = nullptr;
	};

	/**
	 * Prepare a statement
	 */
	Stmt prepare(const std::string& sql);

	/**
	 * Bind parameters
	 */
	bool bindParams(Stmt& stmt, const Params& params);

	/**
	 * Fetch query results
	 */
	Rows fetchResults(Stmt& stmt, size_t maxRows);

	sqlite3* m_db = nullptr;
	std::string m_name;
	std::string m_path;
	std::string m_dataDir;
	mutable std::recursive_mutex m_mutex;
	bool m_inTransaction = false;
#else
	std::string m_name;
	std::string m_path;
#endif // WINGMAN_HAS_SQLITE
};

// ========== DbTable Class ==========
/**
 * DbTable - ORM table helper
 *
 * Provides a simple ORM interface:
 * - create() - create a table
 * - insert() - insert a row
 * - get() - query by ID
 * - where() - build a query
 */
class DbTable {
public:
	/**
	 * Constructor
	 * @param connection database connection
	 * @param tableName table name
	 */
	DbTable(std::shared_ptr<DbConnection> connection, const std::string& tableName);

	/**
	 * Create a table
	 * @param schema table schema definition {field name: type definition}
	 * @return whether the operation succeeded
	 */
	bool create(const Schema& schema);

	/**
	 * Insert a row
	 * @param row row data {field name: value}
	 * @return whether the operation succeeded
	 */
	bool insert(const Row& row);

	/**
	 * Query by ID
	 * @param id ID value
	 * @return query result
	 */
	Row get(const std::string& id);

	/**
	 * Build a query
	 * @param field field name
	 * @param op operator (=, !=, >, >=, <, <=, like, in)
	 * @param value value
	 * @return QueryBuilder
	 */
	QueryBuilder where(const std::string& field, const std::string& op, const std::string& value);

	/**
	 * Get all rows (with the default limit)
	 * @return all rows (at most kDefaultMaxRows rows)
	 */
	Rows all();

	/**
	 * Count
	 * @return number of rows
	 */
	int64_t count();

	/**
	 * Get the table name
	 */
	const std::string& getTableName() const { return m_tableName; }

	/**
	 * Get the connection
	 */
	std::shared_ptr<DbConnection> getConnection() const { return m_connection; }

	/**
	 * Verify whether a table/field name is valid
	 * @param name name
	 * @return whether it is valid
	 */
	static bool isValidIdentifier(const std::string& name);

	/**
	 * Verify whether an operator is valid
	 * @param op operator
	 * @return whether it is valid
	 */
	static bool isValidOperator(const std::string& op);

private:
	std::shared_ptr<DbConnection> m_connection;
	std::string m_tableName;
};

// ========== QueryBuilder Class ==========
/**
 * QueryBuilder - chainable query builder
 *
 * Supports chained calls:
 * query.where("age", ">", "20").orderBy("id", "desc").limit(10).all()
 */
class QueryBuilder {
public:
	/**
	 * Constructor
	 * @param table table object
	 */
	explicit QueryBuilder(DbTable* table);

	/**
	 * WHERE condition
	 * @param field field name
	 * @param op operator
	 * @param value value
	 * @return this
	 */
	QueryBuilder& where(const std::string& field, const std::string& op, const std::string& value);

	/**
	 * Sort
	 * @param field field name
	 * @param direction direction (asc, desc)
	 * @return this
	 */
	QueryBuilder& orderBy(const std::string& field, const std::string& direction = "asc");

	/**
	 * Limit the number of rows
	 * @param limit number of rows
	 * @return this
	 */
	QueryBuilder& limit(size_t limit);

	/**
	 * Get all results
	 * @return query results
	 */
	Rows all();

	/**
	 * Get a single row
	 * @return first row or an empty Row
	 */
	Row first();

	/**
	 * Count
	 * @return number of rows
	 */
	int64_t count();

	/**
	 * Update matching rows
	 * @param row update data
	 * @return whether the operation succeeded
	 */
	bool update(const Row& row);

	/**
	 * Delete matching rows
	 * @return number of deleted rows
	 */
	int deleteRows();

private:
	/**
	 * Build the SQL query
	 */
	std::string buildQuery(bool forCount = false);

	/**
	 * Build the parameter list
	 */
	Params buildParams();

	DbTable* m_table;
	struct WhereClause {
		std::string field;
		std::string op;
		std::string value;
	};
	std::vector<WhereClause> m_wheres;
	struct OrderClause {
		std::string field;
		std::string direction;
	};
	OrderClause m_order;
	size_t m_limit = kDefaultMaxRows;
	bool m_hasOrder = false;
};

// ========== Path Utilities ==========
/**
 * Get the script data directory
 * @return data directory path
 */
std::string getScriptDataDir();

/**
 * Get the database path
 * @param name database name
 * @return database file path
 */
std::string getDatabasePath(const std::string& name);

} // namespace modules
} // namespace script
} // namespace wingman
