/**
 * ScriptValue <-> sol::object bidirectional conversion (lua_marshal) tests.
 *
 * Lua-side mirror of python_marshal_test (libs/python/tests), same scope: both marshal
 * ends are real Lua stack objects, so it must run in an embedded Lua state. This file previously sat at 40%
 * coverage (only sporadic branches triggered indirectly via timer_module), with zero direct tests of the conversion-layer contract.
 *
 * Coverage is contract: scalar/container round trips, lua_isinteger integrality split (42 -> Int, 2.5 -> Float),
 * table array/object smart detection (consecutive integer keys starting at 1 = array, string keys = object, mixed/non-positive
 * integer keys fall into the object branch), callable two-way wrapping (C++ callable marshaled back to Lua via variadic_args
 * argument marshaling, Lua function wrapped as a non-thread-safe ScriptValue callable),
 * userdata falls back to null.
 */
#include <gtest/gtest.h>
#include <sol/sol.hpp>

#include "wingman/lua/lua_marshal.hpp"

using wingman::script::ScriptValue;
using wingman::lua::toLuaObject;
using wingman::lua::toScriptValue;
using wingman::lua::tableToScriptValue;

namespace {

class LuaMarshalTest : public ::testing::Test {
protected:
	void SetUp() override {
		lua_.open_libraries(sol::lib::base);
	}

	sol::state lua_;
};

} // namespace

// ========== toLuaObject: ScriptValue -> Lua ==========

TEST_F(LuaMarshalTest, NullBecomesNil) {
	auto obj = toLuaObject(lua_, ScriptValue::null());
	EXPECT_EQ(obj.get_type(), sol::type::lua_nil);
}

TEST_F(LuaMarshalTest, BoolBecomesBoolean) {
	auto obj = toLuaObject(lua_, ScriptValue::fromBool(true));
	ASSERT_TRUE(obj.is<bool>());
	EXPECT_TRUE(obj.as<bool>());
}

TEST_F(LuaMarshalTest, IntBecomesInteger) {
	auto obj = toLuaObject(lua_, ScriptValue::fromInt(-42));
	EXPECT_EQ(obj.get_type(), sol::type::number);
	// Integrality is a real type attribute in Lua 5.4: -42 must stay integer, not become 42.0
	obj.push(lua_.lua_state());
	EXPECT_TRUE(lua_isinteger(lua_.lua_state(), -1) != 0);
	lua_pop(lua_.lua_state(), 1);
	EXPECT_EQ(obj.as<int64_t>(), -42);
}

TEST_F(LuaMarshalTest, FloatBecomesNumber) {
	auto obj = toLuaObject(lua_, ScriptValue::fromFloat(2.5));
	EXPECT_EQ(obj.get_type(), sol::type::number);
	EXPECT_DOUBLE_EQ(obj.as<double>(), 2.5);
}

TEST_F(LuaMarshalTest, StringBecomesString) {
	auto obj = toLuaObject(lua_, ScriptValue::fromString("翼人 wingman\n\t\"引号\"")); // i18n-keep
	EXPECT_EQ(obj.as<std::string>(), "翼人 wingman\n\t\"引号\""); // i18n-keep
}

TEST_F(LuaMarshalTest, ArrayBecomesSequenceTable) {
	auto obj = toLuaObject(lua_, ScriptValue::fromArray(std::vector<ScriptValue>{
		ScriptValue::fromInt(1), ScriptValue::fromString("two"), ScriptValue::fromFloat(3.5)}));
	auto tbl = obj.as<sol::table>();
	EXPECT_EQ(tbl[1].get<int>(), 1);
	EXPECT_EQ(tbl[2].get<std::string>(), "two");
	EXPECT_DOUBLE_EQ(tbl[3].get<double>(), 3.5);
}

TEST_F(LuaMarshalTest, ObjectBecomesMapTable) {
	auto obj = toLuaObject(lua_, ScriptValue::fromObject(std::unordered_map<std::string, ScriptValue>{
		{"name", ScriptValue::fromString("wingman")},
		{"count", ScriptValue::fromInt(3)},
	}));
	auto tbl = obj.as<sol::table>();
	EXPECT_EQ(tbl["name"].get<std::string>(), "wingman");
	EXPECT_EQ(tbl["count"].get<int>(), 3);
}

TEST_F(LuaMarshalTest, NestedContainersRoundTripThroughLua) {
	ScriptValue inner = ScriptValue::fromObject(std::unordered_map<std::string, ScriptValue>{
		{"x", ScriptValue::fromInt(7)}});
	ScriptValue nested = ScriptValue::fromArray(std::vector<ScriptValue>{inner, ScriptValue::fromString("tail")});
	auto obj = toLuaObject(lua_, nested);
	auto back = toScriptValue(obj);
	ASSERT_TRUE(back.type == ScriptValue::Type::Array);
	ASSERT_EQ(back.arrayVal.size(), 2u);
	ASSERT_TRUE(back.arrayVal[0].type == ScriptValue::Type::Object);
	EXPECT_EQ(back.arrayVal[0].objectVal.at("x").asInt(), 7);
	EXPECT_EQ(back.arrayVal[1].asString(), "tail");
}

TEST_F(LuaMarshalTest, CxxCallableCallableFromLuaWithMarshaledArgs) {
	// C++ callable -> Lua function: variadic_args arguments converted one by one via toScriptValue,
	// the return value converted back to Lua via toLuaObject
	ScriptValue sv = ScriptValue::fromCallable(
		[](const std::vector<ScriptValue>& args) -> ScriptValue {
			EXPECT_EQ(args.size(), 5u);
			EXPECT_EQ(args[0].type, ScriptValue::Type::Int);
			EXPECT_EQ(args[0].asInt(), 21);
			EXPECT_EQ(args[1].type, ScriptValue::Type::String);
			EXPECT_EQ(args[1].asString(), "s");
			EXPECT_EQ(args[2].type, ScriptValue::Type::Bool);
			EXPECT_TRUE(args[2].asBool());
			EXPECT_EQ(args[3].type, ScriptValue::Type::Null);  // Lua nil
			EXPECT_EQ(args[4].type, ScriptValue::Type::Array); // nested table argument
			if (args[4].type != ScriptValue::Type::Array) {
				return ScriptValue::fromInt(-1);
			}
			EXPECT_EQ(args[4].arrayVal.size(), 1u);
			return ScriptValue::fromInt(args[0].asInt() * 2);
		});
	lua_["f"] = toLuaObject(lua_, sv);
	auto r = lua_.safe_script("r = f(21, 's', true, nil, {2}); return r");
	ASSERT_TRUE(r.valid());
	EXPECT_EQ(lua_["r"].get<int>(), 42);
}

TEST_F(LuaMarshalTest, CxxCallableReturningStringRoundTrips) {
	ScriptValue sv = ScriptValue::fromCallable(
		[](const std::vector<ScriptValue>&) -> ScriptValue {
			return ScriptValue::fromString("done");
		}, /*threadSafe=*/true);
	lua_["g"] = toLuaObject(lua_, sv);
	auto r = lua_.safe_script("s = g(); return s");
	ASSERT_TRUE(r.valid());
	EXPECT_EQ(lua_["s"].get<std::string>(), "done");
}

// ========== toScriptValue: sol::object -> ScriptValue ==========

TEST_F(LuaMarshalTest, InvalidObjectBecomesNull) {
	sol::object invalid{};  // default-constructed = invalid
	auto v = toScriptValue(invalid);
	EXPECT_TRUE(v.type == ScriptValue::Type::Null);
}

TEST_F(LuaMarshalTest, NilBecomesNull) {
	auto v = toScriptValue(sol::make_object(lua_, sol::lua_nil));
	EXPECT_TRUE(v.type == ScriptValue::Type::Null);
}

TEST_F(LuaMarshalTest, BoolRoundTrip) {
	lua_.script("b = true");
	auto v = toScriptValue(lua_["b"]);
	EXPECT_EQ(v.type, ScriptValue::Type::Bool);
	EXPECT_TRUE(v.asBool());
}

TEST_F(LuaMarshalTest, IntegerStaysInteger) {
	// lua_isinteger split: 42 written into Lua is an integer; it must come back as Int, not Float
	lua_.script("n = 42");
	auto v = toScriptValue(lua_["n"]);
	EXPECT_EQ(v.type, ScriptValue::Type::Int);
	EXPECT_EQ(v.asInt(), 42);
}

TEST_F(LuaMarshalTest, NonIntegerNumberBecomesFloat) {
	lua_.script("x = 2.5");
	auto v = toScriptValue(lua_["x"]);
	EXPECT_EQ(v.type, ScriptValue::Type::Float);
	EXPECT_DOUBLE_EQ(v.asFloat(), 2.5);
}

TEST_F(LuaMarshalTest, StringRoundTrip) {
	lua_.script("s = '中文\\nvalue'"); // i18n-keep
	auto v = toScriptValue(lua_["s"]);
	EXPECT_EQ(v.type, ScriptValue::Type::String);
	EXPECT_EQ(v.asString(), "中文\nvalue"); // i18n-keep
}

TEST_F(LuaMarshalTest, LuaFunctionBecomesNonThreadSafeCallable) {
	// Lua function wrapped as ScriptValue callable: explicitly NOT thread-safe (line 97
	// contract); arguments converted via toLuaObject before the call, results recovered via toScriptValue
	lua_.script("function g(a, b) return a .. ':' .. b end");
	auto v = toScriptValue(lua_["g"]);
	ASSERT_TRUE(v.isCallable());
	EXPECT_FALSE(v.callableThreadSafe);

	auto result = v.callableVal({ScriptValue::fromString("x"), ScriptValue::fromString("y")});
	EXPECT_EQ(result.type, ScriptValue::Type::String);
	EXPECT_EQ(result.asString(), "x:y");
}

TEST_F(LuaMarshalTest, LuaFunctionWithNumericArgsAndIntReturn) {
	lua_.script("function add(a, b) return a + b end");
	auto v = toScriptValue(lua_["add"]);
	ASSERT_TRUE(v.isCallable());
	auto result = v.callableVal({ScriptValue::fromInt(40), ScriptValue::fromInt(2)});
	EXPECT_EQ(result.type, ScriptValue::Type::Int);
	EXPECT_EQ(result.asInt(), 42);
}

TEST_F(LuaMarshalTest, ErroringLuaFunctionYieldsNull) {
	// Contract: the marshal side explicitly holds sol::protected_function (sol::function's protected
	// leg is only on by default in Debug/NDEBUG-off builds; in Release it throws a C++ exception) -- a Lua error does not
	// throw to the caller; the result.valid()==false leg returns null.
	// Unlike lua_script_engine_test calling executeString directly (the "take the catch leg" path)
	lua_.script("function bad() error('boom') end");
	auto v = toScriptValue(lua_["bad"]);
	ASSERT_TRUE(v.isCallable());
	auto result = v.callableVal({});
	EXPECT_TRUE(result.type == ScriptValue::Type::Null);
}

TEST_F(LuaMarshalTest, UserdataFallsBackToNull) {
	// Types other than nil/bool/number/string/table/function (userdata) -> null fallback
	struct Dummy { int v = 1; };
	auto v = toScriptValue(sol::make_object(lua_, Dummy{}));
	EXPECT_TRUE(v.type == ScriptValue::Type::Null);
}

// ========== tableToScriptValue: array/object smart detection ==========

TEST_F(LuaMarshalTest, SequenceTableBecomesArray) {
	lua_.script("t = {10, 20, 30}");
	auto v = toScriptValue(lua_["t"]);
	ASSERT_EQ(v.type, ScriptValue::Type::Array);
	ASSERT_EQ(v.arrayVal.size(), 3u);
	EXPECT_EQ(v.arrayVal[0].asInt(), 10);
	EXPECT_EQ(v.arrayVal[1].asInt(), 20);
	EXPECT_EQ(v.arrayVal[2].asInt(), 30);
}

TEST_F(LuaMarshalTest, StringKeyTableBecomesObject) {
	lua_.script("t = {name = 'w', n = 3}");
	auto v = toScriptValue(lua_["t"]);
	ASSERT_EQ(v.type, ScriptValue::Type::Object);
	EXPECT_EQ(v.objectVal.at("name").asString(), "w");
	EXPECT_EQ(v.objectVal.at("n").asInt(), 3);
}

TEST_F(LuaMarshalTest, EmptyTableFallsToObjectBranch) {
	// Empty table: isArray stays true but maxIndex==0 -> falls into the object branch -> empty Object (pinning current behavior)
	lua_.script("t = {}");
	auto v = toScriptValue(lua_["t"]);
	EXPECT_EQ(v.type, ScriptValue::Type::Object);
	EXPECT_TRUE(v.objectVal.empty());
}

TEST_F(LuaMarshalTest, MixedStringAndNumberKeysDropNumberKeys) {
	// Mixed keys -> not an array -> the object branch keeps only string keys (numeric keys dropped, pinning current behavior)
	lua_.script("t = {[1] = 'a', b = 'c'}");
	auto v = toScriptValue(lua_["t"]);
	ASSERT_EQ(v.type, ScriptValue::Type::Object);
	EXPECT_EQ(v.objectVal.size(), 1u);
	EXPECT_EQ(v.objectVal.at("b").asString(), "c");
}

TEST_F(LuaMarshalTest, NonPositiveIntegerKeyDisqualifiesArray) {
	// Non-positive integer keys trigger isArray=false (115-116 branch) -> object branch, no string keys -> empty
	lua_.script("t = {[-1] = 'x'}");
	auto v = toScriptValue(lua_["t"]);
	ASSERT_EQ(v.type, ScriptValue::Type::Object);
	EXPECT_TRUE(v.objectVal.empty());
}

TEST_F(LuaMarshalTest, SparseArrayKeepsArrayShapeWithNullHole) {
	// Sparse array {1='a', 3='c'}: still detected as array, maxIndex=3, holes become Null (pinning current behavior)
	lua_.script("t = {[1] = 'a', [3] = 'c'}");
	auto v = toScriptValue(lua_["t"]);
	ASSERT_EQ(v.type, ScriptValue::Type::Array);
	ASSERT_EQ(v.arrayVal.size(), 3u);
	EXPECT_EQ(v.arrayVal[0].asString(), "a");
	EXPECT_EQ(v.arrayVal[1].type, ScriptValue::Type::Null);
	EXPECT_EQ(v.arrayVal[2].asString(), "c");
}

TEST_F(LuaMarshalTest, NestedTableValuesRecursivelyConverted) {
	lua_.script("t = { {1, 2}, {tag = 'deep'} }");
	auto v = toScriptValue(lua_["t"]);
	ASSERT_EQ(v.type, ScriptValue::Type::Array);
	ASSERT_EQ(v.arrayVal.size(), 2u);
	ASSERT_EQ(v.arrayVal[0].type, ScriptValue::Type::Array);
	EXPECT_EQ(v.arrayVal[0].arrayVal[1].asInt(), 2);
	ASSERT_EQ(v.arrayVal[1].type, ScriptValue::Type::Object);
	EXPECT_EQ(v.arrayVal[1].objectVal.at("tag").asString(), "deep");
}

TEST_F(LuaMarshalTest, DirectTableToScriptValueOnTableReference) {
	lua_.script("t = {5, 6}");
	sol::table tbl = lua_["t"];
	auto v = tableToScriptValue(tbl);
	ASSERT_EQ(v.type, ScriptValue::Type::Array);
	EXPECT_EQ(v.arrayVal[1].asInt(), 6);
}
