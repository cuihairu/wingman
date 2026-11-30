#include "wingman/script/modules/db_connection.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>  // std::transform (included explicitly, not relying on transitive includes)
#include <regex>
#include <sstream>
#include <unordered_set>

namespace wingman {
namespace script {
namespace modules {


#ifdef WINGMAN_HAS_SQLITE

namespace {
	// Identifier validation regex
	const std::regex g_identifierRegex("^[A-Za-z_][A-Za-z0-9_]*$");

	// Operator whitelist
	const std::unordered_set<std::string> g_validOperators = {
		"=", "!=", ">", ">=", "<", "<=", "like", "in"
	};

	// SQL type allowlist validation (used to prevent injection)
	bool isValidTypeDef(const std::string& typeDef) {
		for (char c : typeDef) {
			if (c == '(' || c == ')' || c == ';' || c == '\'' || c == '"' || c == '-' || c == '/') {
				return false;
			}
		}
		return true;
	}
} // anonymous namespace

std::string DbConnection::resolvePath(const std::string& name, const std::string& dataDir) {
	if (name == ":memory:") {
		return ":memory:";
	}

	// Reject absolute paths
	if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
		name.find("..") != std::string::npos) {
		spdlog::error("Invalid database name: '{}'. Only simple names and ':memory:' are allowed.", name);
		return "";
	}

	// Build the dataDir/name.db path
	std::filesystem::path dbPath = std::filesystem::path(dataDir) / (name + ".db");

	try {
		return std::filesystem::absolute(dbPath).string();
	} catch (const std::exception& e) {
		spdlog::error("Failed to resolve database path: {}", e.what());
		return "";
	}
}

bool DbConnection::isPathAllowed(const std::string& path, const std::string& dataDir) {
	// Allow special names starting with :memory: (used for isolation)
	if (path.find(":memory:") == 0) {
		return true;
	}

	try {
		auto absPath = std::filesystem::absolute(path);
		auto absDataDir = std::filesystem::absolute(dataDir);

		// Check whether the path is inside dataDir
		auto [aEnd, aDirEnd] = std::mismatch(absPath.begin(), absPath.end(), absDataDir.begin(), absDataDir.end());
		if (aDirEnd != absDataDir.end()) {
			return false;  // dataDir is not a prefix
		}

		return true;
	} catch (const std::exception&) {
		return false;
	}
}

DbConnection::DbConnection(const std::string& name, const std::string& dataDir)
	: m_name(name), m_dataDir(dataDir) {

	m_path = resolvePath(name, dataDir);
	if (m_path.empty() || !isPathAllowed(m_path, dataDir)) {
		spdlog::error("Database path not allowed: '{}'", m_path);
		return;
	}

	sqlite3* db = nullptr;
	int rc = sqlite3_open(m_path.c_str(), &db);
	if (rc != SQLITE_OK) {
		spdlog::error("Failed to open database '{}': {}", m_path, db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
		// Fix the memory leak: on open failure the handle returned by sqlite3 must be closed
		if (db) {
			sqlite3_close(db);
		}
		m_db = nullptr;
		return;
	}

	m_db = db;

	// Enable foreign key constraints
	sqlite3_exec(m_db, "PRAGMA foreign_keys = ON;", nullptr, nullptr, nullptr);

	spdlog::debug("Opened database: {}", m_path);
}

DbConnection::~DbConnection() {
	close();
}

void DbConnection::close() {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if (m_db) {
		sqlite3_close(m_db);
		m_db = nullptr;
		// Do not log here: close is triggered from ~DbConnection, and during
		// process exit the destruction order of static objects is undefined, so
		// the spdlog registry may already be destroyed (ASan measured a
		// heap-use-after-free on an already-destroyed logger). Logging is
		// forbidden on the destruction path.
	}
}

bool DbConnection::isValid() const {
	return m_db != nullptr;
}

DbConnection::Stmt::Stmt(sqlite3_stmt* stmt) : m_stmt(stmt) {}

DbConnection::Stmt::~Stmt() {
	if (m_stmt) {
		sqlite3_finalize(m_stmt);
	}
}

// Stmt provides no move semantics (noted at the declaration): prepare() returns
// a prvalue, and C++17 guaranteed copy elision ensures the move constructor is
// never called, so no move operations are defined here.

DbConnection::Stmt DbConnection::prepare(const std::string& sql) {
	if (!m_db) {
		return Stmt(nullptr);
	}

	sqlite3_stmt* stmt = nullptr;
	const char* tail = nullptr;
	int rc = sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, &tail);
	if (rc != SQLITE_OK) {
		spdlog::error("Failed to prepare SQL: {}", sqlite3_errmsg(m_db));
		return Stmt(nullptr);
	}

	return Stmt(stmt);
}

bool DbConnection::bindParams(Stmt& stmt, const Params& params) {
	if (!stmt) {
		return false;
	}

	int idx = 1;
	for (const auto& param : params) {
		int rc = sqlite3_bind_text(stmt.get(), idx++, param.c_str(), -1, SQLITE_TRANSIENT);
		if (rc != SQLITE_OK) {
			spdlog::error("Failed to bind parameter {}: {}", idx - 1, sqlite3_errmsg(m_db));
			return false;
		}
	}

	return true;
}

Rows DbConnection::fetchResults(Stmt& stmt, size_t maxRows) {
	Rows results;

	if (!stmt) {
		return results;
	}

	int columnCount = sqlite3_column_count(stmt.get());

	while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
		if (results.size() >= maxRows) {
			spdlog::warn("Query reached max rows limit: {}", maxRows);
			break;
		}

		Row row;
		for (int i = 0; i < columnCount; ++i) {
			const char* name = sqlite3_column_name(stmt.get(), i);
			const char* value = reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), i));
			if (name) {
				row[name] = value ? value : "";
			}
		}
		results.push_back(std::move(row));
	}

	return results;
}

bool DbConnection::execute(const std::string& sql, const Params& params) {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);

	if (!m_db) {
		return false;
	}

	auto stmt = prepare(sql);
	if (!stmt) {
		return false;
	}

	if (!bindParams(stmt, params)) {
		return false;
	}

	int rc = sqlite3_step(stmt.get());
	if (rc != SQLITE_DONE) {
		spdlog::error("Failed to execute SQL: {}", sqlite3_errmsg(m_db));
		return false;
	}

	return true;
}

Rows DbConnection::query(const std::string& sql, const Params& params, size_t maxRows) {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);

	if (!m_db) {
		return {};
	}

	auto stmt = prepare(sql);
	if (!stmt) {
		return {};
	}

	if (!bindParams(stmt, params)) {
		return {};
	}

	return fetchResults(stmt, maxRows);
}

std::string DbConnection::scalar(const std::string& sql, const Params& params) {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);

	if (!m_db) {
		return "";
	}

	auto stmt = prepare(sql);
	if (!stmt) {
		return "";
	}

	if (!bindParams(stmt, params)) {
		return "";
	}

	if (sqlite3_step(stmt.get()) == SQLITE_ROW) {
		const char* value = reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), 0));
		return value ? value : "";
	}

	return "";
}

bool DbConnection::transaction(TransactionCallback callback) {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);

	if (!m_db || m_inTransaction) {
		spdlog::error("Cannot start transaction: database invalid or already in transaction");
		return false;
	}

	// Begin transaction
	if (sqlite3_exec(m_db, "BEGIN;", nullptr, nullptr, nullptr) != SQLITE_OK) {
		spdlog::error("Failed to begin transaction: {}", sqlite3_errmsg(m_db));
		return false;
	}

	m_inTransaction = true;

	// Execute the callback
	try {
		callback(*this);

		// Commit transaction
		if (sqlite3_exec(m_db, "COMMIT;", nullptr, nullptr, nullptr) != SQLITE_OK) {
			spdlog::error("Failed to commit transaction: {}", sqlite3_errmsg(m_db));
			sqlite3_exec(m_db, "ROLLBACK;", nullptr, nullptr, nullptr);
			m_inTransaction = false;
			return false;
		}

		m_inTransaction = false;
		return true;
	} catch (const std::exception& e) {
		spdlog::error("Transaction callback failed: {}", e.what());
		sqlite3_exec(m_db, "ROLLBACK;", nullptr, nullptr, nullptr);
		m_inTransaction = false;
		return false;
	}
}

int64_t DbConnection::lastInsertId() const {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if (m_db) {
		return sqlite3_last_insert_rowid(m_db);
	}
	return 0;
}

int DbConnection::changes() const {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if (m_db) {
		return sqlite3_changes(m_db);
	}
	return 0;
}

// Inside the transaction callback, the locked execute/query/scalar variants are
// used directly: m_mutex is a recursive_mutex, so the callback re-entering the
// locked variants cannot deadlock; the former Unlocked variants never had any
// caller (dead code) and were removed in 2026-09.

#else // !WINGMAN_HAS_SQLITE

DbConnection::DbConnection(const std::string& name, const std::string& dataDir)
	: m_name(name), m_path(":memory:") {
	spdlog::error("SQLite support not compiled in");
}

DbConnection::~DbConnection() = default;

void DbConnection::close() {}

bool DbConnection::isValid() const { return false; }

bool DbConnection::execute(const std::string&, const Params&) { return false; }
Rows DbConnection::query(const std::string&, const Params&, size_t) { return {}; }
std::string DbConnection::scalar(const std::string&, const Params&) { return ""; }
bool DbConnection::transaction(TransactionCallback) { return false; }
int64_t DbConnection::lastInsertId() const { return 0; }
int DbConnection::changes() const { return 0; }

#endif // WINGMAN_HAS_SQLITE

// ========== DbTable Implementation ==========

DbTable::DbTable(std::shared_ptr<DbConnection> connection, const std::string& tableName)
	: m_connection(connection), m_tableName(tableName) {

	if (!isValidIdentifier(tableName)) {
		spdlog::error("Invalid table name: '{}'", tableName);
	}
}

bool DbTable::isValidIdentifier(const std::string& name) {
	return std::regex_match(name, g_identifierRegex);
}

bool DbTable::isValidOperator(const std::string& op) {
	std::string lowerOp = op;
	std::transform(lowerOp.begin(), lowerOp.end(), lowerOp.begin(),
				   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return g_validOperators.count(lowerOp) > 0;
}

bool DbTable::create(const Schema& schema) {
	if (!m_connection || !m_connection->isValid()) {
		return false;
	}

	// Validate the table name
	if (!isValidIdentifier(m_tableName)) {
		spdlog::error("Invalid table name: '{}'", m_tableName);
		return false;
	}

	// Build the CREATE TABLE statement
	std::ostringstream sql;
	sql << "CREATE TABLE IF NOT EXISTS " << m_tableName << " (";

	bool first = true;
	for (const auto& [field, typeDef] : schema) {
		if (!isValidIdentifier(field)) {
			spdlog::error("Invalid field name: '{}'", field);
			return false;
		}

		// Validate the type definition (prevents SQL injection)
		if (!isValidTypeDef(typeDef)) {
			spdlog::error("Invalid type definition for field '{}': '{}'. Only basic types and simple constraints allowed.", field, typeDef);
			return false;
		}

		if (!first) sql << ", ";
		first = false;

		sql << field << " " << typeDef;
	}

	sql << ")";

	return m_connection->execute(sql.str());
}

bool DbTable::insert(const Row& row) {
	if (!m_connection || !m_connection->isValid() || row.empty()) {
		return false;
	}

	// Validate the table name
	if (!isValidIdentifier(m_tableName)) {
		return false;
	}

	// Build the INSERT statement
	std::ostringstream sql;
	sql << "INSERT INTO " << m_tableName << " (";

	// Validate field names and build the column list
	std::vector<std::string> fields;
	std::vector<std::string> placeholders;

	for (const auto& [field, value] : row) {
		if (!isValidIdentifier(field)) {
			spdlog::error("Invalid field name: '{}'", field);
			return false;
		}
		fields.push_back(field);
		placeholders.push_back("?");
	}

	// Write the column names
	for (size_t i = 0; i < fields.size(); ++i) {
		if (i > 0) sql << ", ";
		sql << fields[i];
	}

	sql << ") VALUES (";

	// Write the placeholders
	for (size_t i = 0; i < placeholders.size(); ++i) {
		if (i > 0) sql << ", ";
		sql << placeholders[i];
	}

	sql << ")";

	// Build the params
	Params params;
	for (const auto& field : fields) {
		auto it = row.find(field);
		if (it != row.end()) {
			params.push_back(it->second);
		}
	}

	return m_connection->execute(sql.str(), params);
}

Row DbTable::get(const std::string& id) {
	if (!m_connection || !m_connection->isValid()) {
		return {};
	}

	// Assume the first primary key field is named 'id'
	std::string sql = "SELECT * FROM " + m_tableName + " WHERE id = ? LIMIT 1";
	auto results = m_connection->query(sql, {id}, 1);

	if (!results.empty()) {
		return results[0];
	}

	return {};
}

QueryBuilder DbTable::where(const std::string& field, const std::string& op, const std::string& value) {
	QueryBuilder builder(this);
	builder.where(field, op, value);
	return builder;
}

Rows DbTable::all() {
	if (!m_connection || !m_connection->isValid()) {
		return {};
	}

	std::string sql = "SELECT * FROM " + m_tableName + " LIMIT " + std::to_string(kDefaultMaxRows);
	return m_connection->query(sql);
}

int64_t DbTable::count() {
	if (!m_connection || !m_connection->isValid()) {
		return 0;
	}

	std::string sql = "SELECT COUNT(*) FROM " + m_tableName;
	std::string result = m_connection->scalar(sql);

	try {
		return std::stoll(result);
	} catch (...) {
		return 0;
	}
}

// ========== QueryBuilder Implementation ==========

QueryBuilder::QueryBuilder(DbTable* table) : m_table(table) {}

QueryBuilder& QueryBuilder::where(const std::string& field, const std::string& op, const std::string& value) {
	if (DbTable::isValidIdentifier(field) && DbTable::isValidOperator(op)) {
		m_wheres.push_back({field, op, value});
	} else {
		spdlog::warn("Invalid WHERE clause: field='{}', op='{}'", field, op);
	}
	return *this;
}

QueryBuilder& QueryBuilder::orderBy(const std::string& field, const std::string& direction) {
	if (DbTable::isValidIdentifier(field) &&
		(direction == "asc" || direction == "desc" ||
		 direction == "ASC" || direction == "DESC")) {

		m_order.field = field;
		m_order.direction = direction;
		m_hasOrder = true;
	}
	return *this;
}

QueryBuilder& QueryBuilder::limit(size_t limit) {
	m_limit = std::min(limit, kMaxAllowedRows);
	return *this;
}

std::string QueryBuilder::buildQuery(bool forCount) {
	if (!m_table) {
		return "";
	}

	const std::string& tableName = m_table->getTableName();

	if (forCount) {
		std::ostringstream sql;
		sql << "SELECT COUNT(*) FROM " << tableName;

		if (!m_wheres.empty()) {
			sql << " WHERE ";
			for (size_t i = 0; i < m_wheres.size(); ++i) {
				if (i > 0) sql << " AND ";
				sql << m_wheres[i].field << " " << m_wheres[i].op << " ?";
			}
		}

		return sql.str();
	}

	std::ostringstream sql;
	sql << "SELECT * FROM " << tableName;

	if (!m_wheres.empty()) {
		sql << " WHERE ";
		for (size_t i = 0; i < m_wheres.size(); ++i) {
			if (i > 0) sql << " AND ";
			sql << m_wheres[i].field << " " << m_wheres[i].op << " ?";
		}
	}

	if (m_hasOrder) {
		sql << " ORDER BY " << m_order.field << " " << m_order.direction;
	}

	sql << " LIMIT " << m_limit;

	return sql.str();
}

Params QueryBuilder::buildParams() {
	Params params;
	for (const auto& where : m_wheres) {
		params.push_back(where.value);
	}
	return params;
}

Rows QueryBuilder::all() {
	if (!m_table || !m_table->getConnection()) {
		return {};
	}

	std::string sql = buildQuery(false);
	Params params = buildParams();

	return m_table->getConnection()->query(sql, params, m_limit);
}

Row QueryBuilder::first() {
	auto results = all();
	if (!results.empty()) {
		return results[0];
	}
	return {};
}

int64_t QueryBuilder::count() {
	if (!m_table || !m_table->getConnection()) {
		return 0;
	}

	std::string sql = buildQuery(true);
	Params params = buildParams();

	std::string result = m_table->getConnection()->scalar(sql, params);

	try {
		return std::stoll(result);
	} catch (...) {
		return 0;
	}
}

bool QueryBuilder::update(const Row& row) {
	if (!m_table || !m_table->getConnection() || row.empty()) {
		return false;
	}

	const std::string& tableName = m_table->getTableName();

	// Build the UPDATE statement
	std::ostringstream sql;
	sql << "UPDATE " << tableName << " SET ";

	// Separate SET fields from WHERE fields
	std::vector<std::string> setFields;
	std::vector<std::string> setValues;

	for (const auto& [field, value] : row) {
		if (DbTable::isValidIdentifier(field)) {
			setFields.push_back(field);
			setValues.push_back(value);
		}
	}

	if (setFields.empty()) {
		return false;
	}

	// Write the SET clause
	for (size_t i = 0; i < setFields.size(); ++i) {
		if (i > 0) sql << ", ";
		sql << setFields[i] << " = ?";
	}

	// Write the WHERE clause
	if (!m_wheres.empty()) {
		sql << " WHERE ";
		for (size_t i = 0; i < m_wheres.size(); ++i) {
			if (i > 0) sql << " AND ";
			sql << m_wheres[i].field << " " << m_wheres[i].op << " ?";
		}
	}

	// Merge params: SET values + WHERE values
	Params params;
	params.insert(params.end(), setValues.begin(), setValues.end());
	Params whereParams = buildParams();
	params.insert(params.end(), whereParams.begin(), whereParams.end());

	return m_table->getConnection()->execute(sql.str(), params);
}

int QueryBuilder::deleteRows() {
	if (!m_table || !m_table->getConnection()) {
		return 0;
	}

	const std::string& tableName = m_table->getTableName();

	std::ostringstream sql;
	sql << "DELETE FROM " << tableName;

	if (!m_wheres.empty()) {
		sql << " WHERE ";
		for (size_t i = 0; i < m_wheres.size(); ++i) {
			if (i > 0) sql << " AND ";
			sql << m_wheres[i].field << " " << m_wheres[i].op << " ?";
		}
	}

	Params params = buildParams();

	if (m_table->getConnection()->execute(sql.str(), params)) {
		return m_table->getConnection()->changes();
	}

	return 0;
}

} // namespace modules
} // namespace script
} // namespace wingman
