#include <gtest/gtest.h>
#include "test_helpers.hpp" // statically initializes WINGMAN_CONFIG_DIR -> temp dir, avoids polluting the real config
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "wingman/script/modules/db_connection.hpp"
#include <chrono>
#include <filesystem>
#include <stdexcept>

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// db_module.cpp batch-8 coverage close-out (2026-09-23): after batch 7, gcov showed
// DbConnection's open-failure / reject-after-close / bad SQL / nested-transaction
// guards, all validation branches of DbTable and QueryBuilder, and glue-layer forged
// handles (non-Int pointer fields, registry misses, empty args) still uncovered.
// This file uses two paths: C++ driving the public classes directly + calling glue
// functions via ModuleDescriptor.
// It also establishes lifecycle and invalidation-protection cases for the new
// table_close/query_close (fixing the grow-only g_tables/g_queries leak).

namespace {

	ModuleDescriptor getModule(const std::string& name) {
		for (auto& mod : getAllModules()) {
			if (mod.name == name) return mod;
		}
		return {};
	}

	const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod, const std::string& name) {
		for (const auto& f : mod.functions) {
			if (f.name == name) return &f;
		}
		return nullptr;
	}

	ScriptValue makeObj(std::unordered_map<std::string, ScriptValue> fields) {
		return ScriptValue::fromObject(std::move(fields));
	}

	std::string uniqueSuffix() {
		return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
	}

	// DbConnection is non-copyable; open a fresh in-memory db independently
	std::shared_ptr<DbConnection> openMem() {
		return std::make_shared<DbConnection>(":memory:", getScriptDataDir());
	}

} // anonymous namespace

// ========== C++ layer: DbConnection error paths ==========

class DbDeepConnectionTest : public ::testing::Test {
protected:
	void SetUp() override {
		const auto* testInfo = ::testing::UnitTest::GetInstance()->current_test_info();
		testDbName = "__test_db_deep__" + std::string(testInfo->test_suite_name()) + "_" +
					 testInfo->name() + "_" + uniqueSuffix();
		conn = std::make_shared<DbConnection>(testDbName, getScriptDataDir());
		ASSERT_TRUE(conn->isValid());
	}

	void TearDown() override {
		if (conn) {
			conn->close();
			conn.reset();
		}
		std::string dbPath = getDatabasePath(testDbName);
		if (dbPath != ":memory:" && std::filesystem::exists(dbPath)) {
			std::filesystem::remove(dbPath);
		}
	}

	std::shared_ptr<DbConnection> conn;
	std::string testDbName;
};

// Open failure: the target path already exists and is a directory, sqlite3 returns
// CANTOPEN; the constructor must swallow the handle (avoiding a leak of the
// sqlite3-allocated db struct)
TEST_F(DbDeepConnectionTest, OpenFailsWhenTargetPathIsDirectory) {
	auto trapDir = std::filesystem::temp_directory_path() /
				   ("wm_db_trap_" + std::string(::testing::UnitTest::GetInstance()
													 ->current_test_info()
													 ->name()) +
					"_" + uniqueSuffix());
	std::filesystem::create_directories(trapDir / "trap.db");

	{
		DbConnection bad("trap", trapDir.string());
		EXPECT_FALSE(bad.isValid());
		EXPECT_FALSE(bad.execute("CREATE TABLE t (id INTEGER)"));
		EXPECT_TRUE(bad.query("SELECT 1").empty());
		EXPECT_EQ(bad.scalar("SELECT 1"), "");
	}

	std::filesystem::remove_all(trapDir);
}

// After close, every operation is uniformly rejected: execute/query/scalar/transaction
// and the invalid-connection branches of lastInsertId/changes
TEST_F(DbDeepConnectionTest, ClosedConnectionRejectsAllOperations) {
	conn->close();
	ASSERT_FALSE(conn->isValid());

	EXPECT_FALSE(conn->execute("CREATE TABLE t (id INTEGER)"));
	EXPECT_TRUE(conn->query("SELECT 1").empty());
	EXPECT_EQ(conn->scalar("SELECT 1"), "");
	EXPECT_FALSE(conn->transaction([](DbConnection&) {}));
	EXPECT_EQ(conn->lastInsertId(), 0);
	EXPECT_EQ(conn->changes(), 0);
}

// Bad SQL: a prepare failure returns default values through all three entry points
// execute/query/scalar
TEST_F(DbDeepConnectionTest, BadSqlFailsAllEntryPoints) {
	static const char* kBadSql = "THIS IS NOT SQL;;;";
	EXPECT_FALSE(conn->execute(kBadSql));
	EXPECT_TRUE(conn->query(kBadSql).empty());
	EXPECT_EQ(conn->scalar(kBadSql), "");

	// Good table, bad column: prepare fails the same way
	EXPECT_FALSE(conn->execute("SELECT missing_col FROM no_such_table"));
}

// scalar returns an empty string when no row matches (SQLITE_ROW branch not hit)
TEST_F(DbDeepConnectionTest, ScalarWithoutRowsReturnsEmpty) {
	ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)"));
	ASSERT_TRUE(conn->execute("INSERT INTO t (id) VALUES (1)"));
	EXPECT_EQ(conn->scalar("SELECT id FROM t WHERE id = 999"), "");
}

// Nested transaction rejection: calling transaction again inside the callback takes
// the "already in transaction" branch, and the inner callback is never executed
// (rejection happens before BEGIN)
TEST_F(DbDeepConnectionTest, TransactionRejectsNestedCall) {
	bool innerCallbackRan = false;
	ASSERT_TRUE(conn->transaction([this, &innerCallbackRan](DbConnection& tx) {
		EXPECT_FALSE(tx.transaction([&innerCallbackRan](DbConnection&) {
			innerCallbackRan = true;
		}));
	}));
	EXPECT_FALSE(innerCallbackRan);
}

// query maxRows truncation: hits the "reached max rows limit" branch
TEST_F(DbDeepConnectionTest, QueryMaxRowsTruncates) {
	ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)"));
	for (int i = 0; i < 5; ++i) {
		ASSERT_TRUE(conn->execute("INSERT INTO t (id) VALUES (?)", {std::to_string(i)}));
	}
	auto rows = conn->query("SELECT id FROM t", {}, 2);
	EXPECT_EQ(rows.size(), 2u);
	// Without a limit, all rows are returned
	EXPECT_EQ(conn->query("SELECT id FROM t").size(), 5u);
}

// ========== C++ layer: DbTable validation branches ==========

// All five table entry points uniformly reject an invalid connection
TEST(DbDeepTableTest, InvalidConnectionGuards) {
	DbTable nullConnTable(nullptr, "t");
	EXPECT_FALSE(nullConnTable.create({{"id", "INTEGER"}}));
	EXPECT_FALSE(nullConnTable.insert({{"id", "1"}}));
	EXPECT_TRUE(nullConnTable.get("1").empty());
	EXPECT_TRUE(nullConnTable.all().empty());
	EXPECT_EQ(nullConnTable.count(), 0);

	// A closed real connection takes the same isValid() branch
	auto closed = openMem();
	closed->close();
	DbTable closedConnTable(closed, "t");
	EXPECT_FALSE(closedConnTable.create({{"id", "INTEGER"}}));
	EXPECT_FALSE(closedConnTable.insert({{"id", "1"}}));
	EXPECT_TRUE(closedConnTable.get("1").empty());
	EXPECT_TRUE(closedConnTable.all().empty());
	EXPECT_EQ(closedConnTable.count(), 0);
}

// Invalid table name / field name / type definition: injection-guard branches
TEST(DbDeepTableTest, InjectionGuards) {
	DbTable badName(openMem(), "bad name; DROP");
	EXPECT_FALSE(badName.create({{"id", "INTEGER"}}));
	EXPECT_FALSE(badName.insert({{"id", "1"}}));

	DbTable table(openMem(), "t");
	ASSERT_TRUE(table.create({{"id", "INTEGER"}, {"v", "TEXT"}}));

	// Invalid field name
	EXPECT_FALSE(table.create({{"bad field", "INTEGER"}}));
	EXPECT_FALSE(table.insert({{"bad field", "x"}}));
	// Invalid type definition (contains a semicolon -> rejected by isValidTypeDef)
	EXPECT_FALSE(table.create({{"id", "INTEGER; DROP TABLE t"}}));
	// Empty row
	EXPECT_FALSE(table.insert({}));
}

// ========== C++ layer: QueryBuilder validation branches ==========

TEST(DbDeepQueryBuilderTest, InvalidWhereAndOrderClauses) {
	auto connPtr = openMem();
	DbTable table(connPtr, "t");
	ASSERT_TRUE(table.create({{"id", "INTEGER"}, {"v", "TEXT"}}));
	ASSERT_TRUE(table.insert({{"id", "1"}, {"v", "a"}}));
	ASSERT_TRUE(table.insert({{"id", "2"}, {"v", "b"}}));

	// Invalid operator is ignored (warn branch), degrading to a full-table result
	auto badOp = table.where("id", "bogus", "1");
	EXPECT_EQ(badOp.all().size(), 2u);
	// Invalid field name is ignored the same way
	auto badField = table.where("bad field", "=", "1");
	EXPECT_EQ(badField.all().size(), 2u);

	// Both case variants of the direction are legal
	EXPECT_EQ(table.where("id", ">", "0").orderBy("id", "DESC").all().size(), 2u);
	EXPECT_EQ(table.where("id", ">", "0").orderBy("id", "ASC").all().size(), 2u);
	// Invalid direction / invalid field are silently ignored
	EXPECT_EQ(table.where("id", ">", "0").orderBy("id", "sideways").all().size(), 2u);
	EXPECT_EQ(table.where("id", ">", "0").orderBy("bad field", "asc").all().size(), 2u);
}

TEST(DbDeepQueryBuilderTest, NullTableGuardsAndEmptyResults) {
	// Null table pointer: all/count/deleteRows guard uniformly
	QueryBuilder nullQ(nullptr);
	EXPECT_TRUE(nullQ.all().empty());
	EXPECT_TRUE(nullQ.first().empty());
	EXPECT_EQ(nullQ.count(), 0);
	EXPECT_EQ(nullQ.deleteRows(), 0);
	EXPECT_FALSE(nullQ.update({{"id", "1"}}));

	// Real connection but no matching rows: first empty-result branch
	DbTable table(openMem(), "t");
	ASSERT_TRUE(table.create({{"id", "INTEGER"}}));
	auto noMatch = table.where("id", "=", "999");
	EXPECT_TRUE(noMatch.first().empty());
	EXPECT_EQ(noMatch.count(), 0);
}

TEST(DbDeepQueryBuilderTest, UpdateValidationAndDeleteFailure) {
	auto connPtr = openMem();
	DbTable table(connPtr, "t");
	ASSERT_TRUE(table.create({{"id", "INTEGER"}, {"v", "TEXT"}}));
	ASSERT_TRUE(table.insert({{"id", "1"}, {"v", "a"}}));

	// Empty row / row with all-invalid field names -> update rejects
	auto q = table.where("id", "=", "1");
	EXPECT_FALSE(q.update({}));
	EXPECT_FALSE(q.update({{"bad field", "x"}}));

	// A valid update hits and takes effect
	EXPECT_TRUE(q.update({{"v", "b"}}));
	EXPECT_EQ(table.get("1")["v"], "b");

	// Invalid table name -> DELETE statement SQL syntax error -> execute fails -> returns 0
	DbTable badTable(connPtr, "bad name; DROP");
	EXPECT_EQ(badTable.where("id", "=", "1").deleteRows(), 0);
}

// ========== Glue layer: forged handles and registry guards ==========

class DbDeepGlueTest : public ::testing::Test {
protected:
	void SetUp() override {
		mod_ = getModule("db");
		ASSERT_FALSE(mod_.name.empty());
	}

	ScriptValue call(const std::string& fn, std::vector<ScriptValue> args) {
		const auto* f = findFunction(mod_, fn);
		EXPECT_NE(f, nullptr);
		if (!f) return ScriptValue::null();
		return (*f)(std::move(args));
	}

	ScriptValue open() {
		return call("open", {ScriptValue::fromString(":memory:")});
	}

	void closeConn(const ScriptValue& conn) {
		call("close", {conn});
	}

	ModuleDescriptor mod_;
};

// __conn_ptr__ present but not Int / points outside the registry -> extractConnection rejects
TEST_F(DbDeepGlueTest, ForgedConnectionHandlesRejected) {
	auto conn = open();
	ASSERT_TRUE(conn.isObject());

	ScriptValue stringPtr = makeObj({{"__conn_ptr__", ScriptValue::fromString("not-a-ptr")}});
	EXPECT_FALSE(call("execute", {stringPtr, ScriptValue::fromString("SELECT 1")}).asBool());
	EXPECT_FALSE(call("close", {stringPtr}).asBool());

	// Missing field
	ScriptValue noField = makeObj({{"other", ScriptValue::fromInt(1)}});
	EXPECT_FALSE(call("execute", {noField, ScriptValue::fromString("SELECT 1")}).asBool());

	// Int but not in the registry (simulating a released/forged handle)
	ScriptValue stalePtr = makeObj({{"__conn_ptr__", ScriptValue::fromInt(123456789)}});
	EXPECT_FALSE(call("execute", {stalePtr, ScriptValue::fromString("SELECT 1")}).asBool());

	closeConn(conn);
}

// __table_ptr__ variant: non-Int / missing field / registry miss -> all table_* reject
TEST_F(DbDeepGlueTest, ForgedTableHandlesRejected) {
	EXPECT_FALSE(call("table_create", {ScriptValue::fromString("str"), makeObj({})}).asBool());

	ScriptValue stringPtr = makeObj({{"__table_ptr__", ScriptValue::fromString("x")}});
	EXPECT_FALSE(call("table_create", {stringPtr, makeObj({})}).asBool());

	ScriptValue noField = makeObj({{"other", ScriptValue::fromInt(2)}});
	EXPECT_TRUE(call("table_get", {noField, ScriptValue::fromString("1")}).isNull());

	ScriptValue stalePtr = makeObj({{"__table_ptr__", ScriptValue::fromInt(987654321)}});
	EXPECT_FALSE(call("table_create", {stalePtr, makeObj({})}).asBool());
	EXPECT_FALSE(call("table_insert", {stalePtr, makeObj({})}).asBool());
	EXPECT_TRUE(call("table_get", {stalePtr, ScriptValue::fromString("1")}).isNull());
	EXPECT_TRUE(call("table_where", {stalePtr, ScriptValue::fromString("f"),
									 ScriptValue::fromString("="), ScriptValue::fromString("v")})
					 .isNull());
	EXPECT_EQ(call("table_all", {stalePtr}).size(), 0u);
	EXPECT_EQ(call("table_count", {stalePtr}).asInt(), 0);
}

// __query_ptr__ variant: missing field / non-Int / registry miss -> all seven query_* degrade
TEST_F(DbDeepGlueTest, ForgedQueryHandlesRejected) {
	ScriptValue noField = makeObj({{"other", ScriptValue::fromInt(3)}});
	EXPECT_EQ(call("query_all", {noField}).size(), 0u);
	EXPECT_TRUE(call("query_first", {noField}).isNull());

	ScriptValue stringPtr = makeObj({{"__query_ptr__", ScriptValue::fromString("x")}});
	EXPECT_EQ(call("query_count", {stringPtr}).asInt(), 0);

	ScriptValue stalePtr = makeObj({{"__query_ptr__", ScriptValue::fromInt(555555)}});
	EXPECT_EQ(call("query_all", {stalePtr}).size(), 0u);
	EXPECT_TRUE(call("query_first", {stalePtr}).isNull());
	EXPECT_EQ(call("query_count", {stalePtr}).asInt(), 0);
	EXPECT_FALSE(call("query_update", {stalePtr, makeObj({})}).asBool());
	EXPECT_EQ(call("query_delete", {stalePtr}).asInt(), 0);

	// limit/order_by return the handle unchanged for an invalid handle (chained degradation)
	EXPECT_TRUE(call("query_limit", {stalePtr, ScriptValue::fromInt(5)})
					 .isObject());
	EXPECT_TRUE(call("query_order_by", {stalePtr, ScriptValue::fromString("id"),
										ScriptValue::fromString("asc")})
					 .isObject());
}

// query_* empty-args branches
TEST_F(DbDeepGlueTest, QueryFunctionsEmptyArgs) {
	EXPECT_EQ(call("query_all", {}).size(), 0u);
	EXPECT_TRUE(call("query_first", {}).isNull());
	EXPECT_EQ(call("query_count", {}).asInt(), 0);
	EXPECT_FALSE(call("query_update", {}).asBool());
	EXPECT_EQ(call("query_delete", {}).asInt(), 0);
	EXPECT_FALSE(call("query_close", {}).asBool());
	EXPECT_FALSE(call("table_close", {}).asBool());

	// query_limit missing the second argument: returns the object unchanged
	ScriptValue q = makeObj({{"__query_ptr__", ScriptValue::fromInt(1)}});
	EXPECT_TRUE(call("query_limit", {q}).isObject());
	EXPECT_TRUE(call("query_order_by", {q}).isObject());
}

// query_limit negative rejection and non-Int fallback to the default cap
TEST_F(DbDeepGlueTest, QueryLimitValidation) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("CREATE TABLE t (id INTEGER)")}).asBool());
	for (int i = 0; i < 6; ++i) {
		ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("INSERT INTO t (id) VALUES (?)"),
									 ScriptValue::fromArray({ScriptValue::fromInt(i)})})
						 .asBool());
	}
	auto tbl = call("table", {conn, ScriptValue::fromString("t")});
	ASSERT_TRUE(tbl.isObject());
	auto query = call("table_where", {tbl, ScriptValue::fromString("id"),
									  ScriptValue::fromString(">="), ScriptValue::fromString("0")});
	ASSERT_TRUE(query.isObject());

	// Negative rejected: returns the original object without truncating (all 6 rows)
	EXPECT_TRUE(call("query_limit", {query, ScriptValue::fromInt(-5)}).isObject());
	EXPECT_EQ(call("query_all", {query}).size(), 6u);
	// Non-Int: falls back to kDefaultMaxRows (no error)
	EXPECT_TRUE(call("query_limit", {query, ScriptValue::fromString("many")}).isObject());
	EXPECT_EQ(call("query_all", {query}).size(), 6u);

	// order_by with an uppercase direction and an empty-string direction
	EXPECT_TRUE(call("query_order_by", {query, ScriptValue::fromString("id"),
										ScriptValue::fromString("DESC")})
					 .isObject());
	EXPECT_TRUE(call("query_order_by", {query, ScriptValue::fromString("id"), ScriptValue::fromString("")})
					 .isObject());

	closeConn(conn);
}

// query_first on an empty table -> null (row.empty branch)
TEST_F(DbDeepGlueTest, QueryFirstOnEmptyTableReturnsNull) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("CREATE TABLE t (id INTEGER)")}).asBool());
	auto tbl = call("table", {conn, ScriptValue::fromString("t")});
	auto query = call("table_where", {tbl, ScriptValue::fromString("id"),
									  ScriptValue::fromString("="), ScriptValue::fromString("999")});
	EXPECT_TRUE(call("query_first", {query}).isNull());
	EXPECT_EQ(call("query_count", {query}).asInt(), 0);
	closeConn(conn);
}

// query_update with a non-Object row argument -> false
TEST_F(DbDeepGlueTest, QueryUpdateNonObjectRowRejected) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("CREATE TABLE t (id INTEGER)")}).asBool());
	auto tbl = call("table", {conn, ScriptValue::fromString("t")});
	auto query = call("table_where", {tbl, ScriptValue::fromString("id"),
									  ScriptValue::fromString("="), ScriptValue::fromString("1")});
	EXPECT_FALSE(call("query_update", {query, ScriptValue::fromString("not-an-object")}).asBool());
	closeConn(conn);
}

// db.query / db.scalar with parameter arrays + stringification of Null/Object array elements
TEST_F(DbDeepGlueTest, QueryAndScalarWithParamArrays) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString(
		"CREATE TABLE t (id INTEGER, a TEXT, b TEXT)")}).asBool());

	// params array containing null and object elements -> scriptValueToString's
	// Null/default branches; the first parameter lands in the id column (integer
	// semantics), the other two go through the exceptional type conversions
	ScriptValue exotic = ScriptValue::fromArray({
		ScriptValue::fromInt(7),                   // Int -> "7"
		ScriptValue::null(),                       // Null -> empty string
		makeObj({{"ignored", ScriptValue::fromInt(1)}}), // Object -> asString() default
	});
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString(
		"INSERT INTO t (id, a, b) VALUES (?, ?, ?)"), exotic}).asBool());

	// query carrying a parameter array (previously only the no-arg path was tested)
	auto rows = call("query", {conn, ScriptValue::fromString("SELECT id FROM t WHERE id = ?"),
							   ScriptValue::fromArray({ScriptValue::fromString("7")})});
	ASSERT_EQ(rows.size(), 1u);

	// scalar with a parameter array: reads back id's integer semantics (Object/null
	// elements degrade to empty strings in storage via asString() without erroring —
	// glue params semantics are "best-effort stringification")
	auto id = call("scalar", {conn, ScriptValue::fromString("SELECT id FROM t WHERE a IS NULL OR a = ''"),
							  ScriptValue::fromArray({})});
	EXPECT_EQ(id.asString(), "7");

	closeConn(conn);
}

// open("") with an empty name falls back to :memory:
TEST_F(DbDeepGlueTest, OpenEmptyNameFallsBackToMemory) {
	auto conn = call("open", {ScriptValue::fromString("")});
	ASSERT_TRUE(conn.isObject());
	ASSERT_NE(conn.get("__conn_name__"), nullptr);
	EXPECT_EQ(conn.get("__conn_name__")->asString(), ":memory:");
	closeConn(conn);
}

// ========== Glue layer: table_close / query_close lifecycle (leak-fix regression) ==========

TEST_F(DbDeepGlueTest, TableCloseReleasesAndInvalidatesHandle) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("CREATE TABLE t (id INTEGER)")}).asBool());
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("INSERT INTO t (id) VALUES (1)")}).asBool());

	auto tbl = call("table", {conn, ScriptValue::fromString("t")});
	ASSERT_TRUE(tbl.isObject());
	EXPECT_EQ(call("table_count", {tbl}).asInt(), 1);

	// First close succeeds; afterwards the stale handle is rejected by the registry
	// guard; repeated close fails
	EXPECT_TRUE(call("table_close", {tbl}).asBool());
	EXPECT_EQ(call("table_count", {tbl}).asInt(), 0);
	EXPECT_EQ(call("table_all", {tbl}).size(), 0u);
	EXPECT_FALSE(call("table_close", {tbl}).asBool());

	closeConn(conn);
}

TEST_F(DbDeepGlueTest, QueryCloseReleasesAndInvalidatesHandle) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("CREATE TABLE t (id INTEGER)")}).asBool());
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("INSERT INTO t (id) VALUES (1)")}).asBool());

	auto tbl = call("table", {conn, ScriptValue::fromString("t")});
	auto query = call("table_where", {tbl, ScriptValue::fromString("id"),
									  ScriptValue::fromString("="), ScriptValue::fromString("1")});
	ASSERT_TRUE(query.isObject());
	EXPECT_EQ(call("query_count", {query}).asInt(), 1);

	EXPECT_TRUE(call("query_close", {query}).asBool());
	EXPECT_EQ(call("query_count", {query}).asInt(), 0);
	EXPECT_EQ(call("query_all", {query}).size(), 0u);
	EXPECT_FALSE(call("query_close", {query}).asBool());

	closeConn(conn);
}

// Create table/query in a loop then close all: handle values may be reused by new
// objects, so close must only affect its own handle
TEST_F(DbDeepGlueTest, RepeatedCreateCloseCycles) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString("CREATE TABLE t (id INTEGER)")}).asBool());

	for (int i = 0; i < 8; ++i) {
		auto tbl = call("table", {conn, ScriptValue::fromString("t")});
		ASSERT_TRUE(tbl.isObject());
		EXPECT_EQ(call("table_count", {tbl}).asInt(), 0);

		// Build and consume the query while the table is still valid, then release
		// both handles in turn
		auto query = call("table_where", {tbl, ScriptValue::fromString("id"),
										  ScriptValue::fromString("="), ScriptValue::fromString("x")});
		ASSERT_TRUE(query.isObject());
		EXPECT_EQ(call("query_count", {query}).asInt(), 0);
		EXPECT_TRUE(call("query_close", {query}).asBool());
		EXPECT_TRUE(call("table_close", {tbl}).asBool());
	}

	closeConn(conn);
}

// ========== C++ layer: path whitelist and bind/step error branches (2026-11-08 close-out) ==========

// Binding extra params to single-placeholder SQL: the second bind is out of range
// (SQLITE_RANGE) -> the bindParams error branch returns default values through the
// three entry points execute/query/scalar, and the connection stays usable
TEST_F(DbDeepConnectionTest, BindParamCountMismatchFailsAllEntryPoints) {
	ASSERT_TRUE(conn->execute("CREATE TABLE t (id TEXT)"));
	EXPECT_FALSE(conn->execute("SELECT ?", {"a", "b"}));
	EXPECT_TRUE(conn->query("SELECT ?", {"a", "b"}).empty());
	EXPECT_EQ(conn->scalar("SELECT ?", {"a", "b"}), "");

	EXPECT_TRUE(conn->execute("INSERT INTO t (id) VALUES (?)", {"ok"}));
	EXPECT_EQ(conn->scalar("SELECT id FROM t"), "ok");
}

// Step-phase error (prepare/bind both succeed): NOT NULL constraint violation ->
// execute false, and the connection is not corrupted after the failure
TEST_F(DbDeepConnectionTest, ExecuteStepErrorConstraintViolation) {
	ASSERT_TRUE(conn->execute("CREATE TABLE t (id TEXT NOT NULL)"));
	EXPECT_FALSE(conn->execute("INSERT INTO t (id) VALUES (NULL)"));
	EXPECT_TRUE(conn->execute("INSERT INTO t (id) VALUES ('x')"));
	EXPECT_EQ(conn->scalar("SELECT id FROM t"), "x");
}

// count() on a missing table/column: scalar returns an empty string -> swallowed
// stoll throw -> 0
TEST(DbDeepCountFallbackTest, CountOnMissingTableOrColumnReturnsZero) {
	auto connPtr = openMem();
	DbTable ghost(connPtr, "no_such_table_cov4");
	EXPECT_EQ(ghost.count(), 0);

	ASSERT_TRUE(connPtr->execute("CREATE TABLE real_t (id INTEGER)"));
	DbTable table(connPtr, "real_t");
	QueryBuilder qb(&table);
	qb.where("no_such_col", "=", "1");
	EXPECT_EQ(qb.count(), 0);
}

// Glue: scalar with a non-empty parameter array (the params parsing loop was previously
// only reached with empty arrays)
TEST_F(DbDeepGlueTest, ScalarWithNonEmptyParamArray) {
	auto conn = open();
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString(
		"CREATE TABLE t (id INTEGER, a TEXT)")}).asBool());
	ASSERT_TRUE(call("execute", {conn, ScriptValue::fromString(
		"INSERT INTO t (id, a) VALUES (?, ?)"),
		ScriptValue::fromArray({ScriptValue::fromInt(7), ScriptValue::fromString("x")})}).asBool());

	auto v = call("scalar", {conn, ScriptValue::fromString("SELECT a FROM t WHERE id = ?"),
							 ScriptValue::fromArray({ScriptValue::fromInt(7)})});
	EXPECT_EQ(v.asString(), "x");

	closeConn(conn);
}

// Glue: transaction rejects handles outside the registry (dbTransaction's own
// extractConnection copy; previously only execute's same-named branch was tested)
TEST_F(DbDeepGlueTest, TransactionRejectsStaleHandle) {
	ScriptValue stale = makeObj({{"__conn_ptr__", ScriptValue::fromInt(123456789)}});
	ScriptValue cb = ScriptValue::fromCallable(
		[](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true);
	EXPECT_FALSE(call("transaction", {stale, cb}).asBool());
}
