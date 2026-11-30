#include <gtest/gtest.h>
#include "wingman/script/module_registry.hpp"

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// ini_module.cpp batch-8 coverage close-out (2026-09-23): ini_module_test.cpp covered the
// regular encode/decode/round-trip/merge main paths; this file fills in the remaining branches -- the \r \t \\ and
// invalid escapes of the escape matrix, decode tolerance for malformed lines/malformed sections, encode warning paths for
// invalid key/section names, get/set/delete/has_* argument and type defenses, merge type-override branches.

namespace {

	ModuleDescriptor getIniModule() {
		for (auto& mod : getAllModules()) {
			if (mod.name == "ini") return mod;
		}
		return {};
	}

	ScriptValue call(const ModuleDescriptor& mod, const std::string& fn, std::vector<ScriptValue> args) {
		for (const auto& f : mod.functions) {
			if (f.name == fn) return f.func(args);
		}
		return ScriptValue::null();
	}

	ScriptValue obj(std::unordered_map<std::string, ScriptValue> fields) {
		return ScriptValue::fromObject(std::move(fields));
	}

	class IniBranchTest : public ::testing::Test {
	protected:
		void SetUp() override {
			mod_ = getIniModule();
			ASSERT_FALSE(mod_.name.empty());
		}

		ScriptValue call(const std::string& fn, std::vector<ScriptValue> args) {
			return ::call(mod_, fn, std::move(args));
		}

		ModuleDescriptor mod_;
	};

} // anonymous namespace

// ========== decode tolerance ==========

// Invalid section lines and invalid key=value lines: warn and skip, the rest parses normally
TEST_F(IniBranchTest, DecodeMalformedLinesSkipped) {
	auto result = call("decode", {ScriptValue::fromString(
		"[unclosed\n"     // section missing the closing bracket
		"[]\n"            // empty section name -> legal after trim? An empty name still creates a section
		"no_equals_here\n" // no equals sign
		"=novalue\n"      // empty key
		"ok = fine\n")});

	ASSERT_TRUE(result.isObject());
	// All invalid lines are skipped; only valid kv entries enter the global section
	ASSERT_NE(result.get(""), nullptr);
	EXPECT_NE(result.get("")->get("ok"), nullptr);
	EXPECT_EQ(result.get("")->get("ok")->asString(), "fine");
	EXPECT_EQ(result.get("")->get("no_equals_here"), nullptr);
	EXPECT_EQ(result.get("")->get(""), nullptr);
}

// decode with empty args -> empty object
TEST_F(IniBranchTest, DecodeEmptyArgsReturnsEmptyObject) {
	auto result = call("decode", {});
	EXPECT_TRUE(result.isObject());
	EXPECT_EQ(result.size(), 0u);
}

// Unknown escape sequences keep the backslash as-is
TEST_F(IniBranchTest, DecodeUnknownEscapeKeepsBackslash) {
	auto result = call("decode", {ScriptValue::fromString("[s]\nv = a\\xb\n")});
	ASSERT_TRUE(result.isObject());
	const auto* sec = result.get("s");
	ASSERT_NE(sec, nullptr);
	const auto* v = sec->get("v");
	ASSERT_NE(v, nullptr);
	EXPECT_EQ(v->asString(), "a\\xb");
}

// ========== encode defense and escape matrix ==========

// Non-object input -> empty string
TEST_F(IniBranchTest, EncodeRejectsNonObject) {
	EXPECT_EQ(call("encode", {}).asString(), "");
	EXPECT_EQ(call("encode", {ScriptValue::fromString("not-an-object")}).asString(), "");
}

// Sections whose value is not an Object are skipped (no invalid INI emitted)
TEST_F(IniBranchTest, EncodeSkipsNonObjectSection) {
	auto data = obj({
		{"bad", ScriptValue::fromString("i-am-a-string")},
		{"good", obj({{"k", ScriptValue::fromString("v")}})},
	});
	auto out = call("encode", {data});
	EXPECT_EQ(out.asString().find("bad"), std::string::npos);
	EXPECT_NE(out.asString().find("[good]"), std::string::npos);
}

// Invalid key/section name characters trigger a warning but still produce output (degrades without failing)
TEST_F(IniBranchTest, EncodeWarnsInvalidKeyAndSectionNames) {
	auto data = obj({
		{"sec]tion", obj({{"we=ird", ScriptValue::fromString("1")}})},
	});
	auto out = call("encode", {data});
	EXPECT_NE(out.asString().find("we=ird=1"), std::string::npos);
	EXPECT_NE(out.asString().find("[sec]tion]"), std::string::npos);
}

// Control-character escape matrix: \n \r \t \\ encoded then decoded back (round trip)
TEST_F(IniBranchTest, EscapeMatrixRoundTrip) {
	const std::string tricky = "line1\nline2\rret\ttab\\slash";
	auto data = obj({{"s", obj({{"v", ScriptValue::fromString(tricky)}})}});

	auto encoded = call("encode", {data});
	// The encoded result has no bare control characters on a single line
	EXPECT_EQ(encoded.asString().find("\r"), std::string::npos);
	EXPECT_EQ(encoded.asString().find("\t"), std::string::npos);

	auto decoded = call("decode", {encoded});
	const auto* v = decoded.get("s")->get("v");
	ASSERT_NE(v, nullptr);
	EXPECT_EQ(v->asString(), tricky);
}

// ========== get / set / delete defense branches ==========

TEST_F(IniBranchTest, GetDefensiveBranches) {
	auto data = obj({{"s", obj({{"k", ScriptValue::fromString("v")}})}});

	EXPECT_TRUE(call("get", {}).isNull());                       // missing arg
	EXPECT_TRUE(call("get", {ScriptValue::fromString("str"), ScriptValue::fromString("s")}).isNull());
	EXPECT_TRUE(call("get", {data, ScriptValue::fromString("noexist")}).isNull()); // section does not exist
	// section value not an Object
	auto bad = obj({{"s", ScriptValue::fromString("notobj")}});
	EXPECT_TRUE(call("get", {bad, ScriptValue::fromString("s")}).isNull());
	// key does not exist -> null
	EXPECT_TRUE(call("get", {data, ScriptValue::fromString("s"), ScriptValue::fromString("nokey")}).isNull());
	// key exists -> value
	EXPECT_EQ(call("get", {data, ScriptValue::fromString("s"), ScriptValue::fromString("k")}).asString(), "v");
}

TEST_F(IniBranchTest, SetDefensiveBranches) {
	auto data = obj({{"s", obj({{"k", ScriptValue::fromString("old")}})}});

	EXPECT_TRUE(call("set", {data, ScriptValue::fromString("s")}).isNull());            // missing key
	EXPECT_TRUE(call("set", {ScriptValue::fromString("str"), ScriptValue::fromString("s"),
							 ScriptValue::fromString("k"), ScriptValue::fromString("v")}).isNull()); // not an Object
	// section value not an Object -> cannot merge -> null
	auto bad = obj({{"s", ScriptValue::fromString("notobj")}});
	EXPECT_TRUE(call("set", {bad, ScriptValue::fromString("s"), ScriptValue::fromString("k"),
							 ScriptValue::fromString("v")}).isNull());
	// Normal set: new section created / old value overwritten
	auto out1 = call("set", {data, ScriptValue::fromString("new"), ScriptValue::fromString("k"),
							 ScriptValue::fromString("v")});
	ASSERT_TRUE(out1.isObject());
	EXPECT_EQ(out1.get("new")->get("k")->asString(), "v");
	// Original data not modified in place (copy semantics)
	EXPECT_EQ(data.get("new"), nullptr);

	auto out2 = call("set", {data, ScriptValue::fromString("s"), ScriptValue::fromString("k"),
							 ScriptValue::fromString("fresh")});
	EXPECT_EQ(out2.get("s")->get("k")->asString(), "fresh");
	EXPECT_EQ(data.get("s")->get("k")->asString(), "old");
}

TEST_F(IniBranchTest, DeleteDefensiveBranches) {
	auto data = obj({
		{"s", obj({{"k", ScriptValue::fromString("v")}, {"k2", ScriptValue::fromString("v2")}})},
		{"t", ScriptValue::fromString("notobj")},
	});

	EXPECT_TRUE(call("delete", {}).isNull());                   // missing arg
	EXPECT_TRUE(call("delete", {ScriptValue::fromString("str"), ScriptValue::fromString("s")}).isNull());
	// section value not an Object -> return a copy as-is
	auto out1 = call("delete", {data, ScriptValue::fromString("t"), ScriptValue::fromString("k")});
	ASSERT_TRUE(out1.isObject());
	EXPECT_NE(out1.get("t"), nullptr);
	// Delete key / delete the whole section
	auto out2 = call("delete", {data, ScriptValue::fromString("s"), ScriptValue::fromString("k")});
	EXPECT_EQ(out2.get("s")->get("k"), nullptr);
	EXPECT_NE(out2.get("s")->get("k2"), nullptr);
	auto out3 = call("delete", {data, ScriptValue::fromString("s")});
	EXPECT_EQ(out3.get("s"), nullptr);
}

// ========== has_section / has_key / sections / keys defense branches ==========

TEST_F(IniBranchTest, HasSectionAndHasKeyDefensive) {
	auto data = obj({{"s", obj({{"k", ScriptValue::fromString("v")}})}});
	auto bad = obj({{"s", ScriptValue::fromString("notobj")}});

	EXPECT_FALSE(call("has_section", {data}).asBool());
	EXPECT_FALSE(call("has_section", {ScriptValue::fromString("x"), ScriptValue::fromString("s")}).asBool());
	EXPECT_TRUE(call("has_section", {data, ScriptValue::fromString("s")}).asBool());
	EXPECT_FALSE(call("has_section", {data, ScriptValue::fromString("no")}).asBool());

	EXPECT_FALSE(call("has_key", {data, ScriptValue::fromString("s")}).asBool());
	EXPECT_FALSE(call("has_key", {ScriptValue::fromString("x"), ScriptValue::fromString("s"),
								  ScriptValue::fromString("k")}).asBool());
	EXPECT_TRUE(call("has_key", {data, ScriptValue::fromString("s"), ScriptValue::fromString("k")}).asBool());
	EXPECT_FALSE(call("has_key", {data, ScriptValue::fromString("s"), ScriptValue::fromString("no")}).asBool());
	// section value not an Object -> false
	EXPECT_FALSE(call("has_key", {bad, ScriptValue::fromString("s"), ScriptValue::fromString("k")}).asBool());
}

TEST_F(IniBranchTest, SectionsAndKeysDefensive) {
	auto data = obj({{"s", obj({{"k", ScriptValue::fromString("v")}})}});

	EXPECT_EQ(call("sections", {}).size(), 0u);
	EXPECT_EQ(call("sections", {ScriptValue::fromString("x")}).size(), 0u);
	EXPECT_EQ(call("sections", {data}).size(), 1u);

	EXPECT_EQ(call("keys", {}).size(), 0u);                    // missing arg
	EXPECT_EQ(call("keys", {ScriptValue::fromString("x"), ScriptValue::fromString("s")}).size(), 0u);
	EXPECT_EQ(call("keys", {data, ScriptValue::fromString("noexist")}).size(), 0u);
	EXPECT_EQ(call("keys", {data, ScriptValue::fromString("s")}).size(), 1u);
}

// ========== merge defense and type override ==========

TEST_F(IniBranchTest, MergeDefensiveAndTypeOverride) {
	EXPECT_TRUE(call("merge", {}).isNull());                   // missing arg
	EXPECT_TRUE(call("merge", {ScriptValue::fromString("x")}).isNull());
	EXPECT_TRUE(call("merge", {ScriptValue::fromString("x"),
							   ScriptValue::fromString("y")}).isNull());

	// Same-name section type mismatch (object vs string) -> whole replacement
	auto base = obj({
		{"keep", obj({{"a", ScriptValue::fromString("1")}})},
		{"clash", obj({{"old", ScriptValue::fromString("x")}})},
	});
	auto patch = obj({
		{"clash", ScriptValue::fromString("scalar-wins")},
		{"new", obj({{"b", ScriptValue::fromString("2")}})},
	});
	auto merged = call("merge", {base, patch});
	ASSERT_TRUE(merged.isObject());
	EXPECT_EQ(merged.get("clash")->asString(), "scalar-wins");   // type override
	EXPECT_EQ(merged.get("keep")->get("a")->asString(), "1");    // untouched section preserved
	EXPECT_EQ(merged.get("new")->get("b")->asString(), "2");     // new section copied
	// base not modified in place
	EXPECT_TRUE(base.get("clash")->isObject());
}
