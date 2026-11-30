#include "wingman/lua/lua_marshal.hpp"

namespace wingman {
namespace lua {

sol::object toLuaObject(sol::state_view& lua, const script::ScriptValue& value) {
	switch (value.type) {
	case script::ScriptValue::Type::Null:
		return sol::make_object(lua, sol::nil);
	case script::ScriptValue::Type::Bool:
		return sol::make_object(lua, value.boolVal);
	case script::ScriptValue::Type::Int:
		return sol::make_object(lua, value.intVal);
	case script::ScriptValue::Type::Float:
		return sol::make_object(lua, value.floatVal);
	case script::ScriptValue::Type::String:
		return sol::make_object(lua, value.strVal);
	case script::ScriptValue::Type::Array: {
		sol::table tbl = lua.create_table(static_cast<int>(value.arrayVal.size()), 0);
		int i = 1;
		for (const auto& elem : value.arrayVal) {
			tbl[i++] = toLuaObject(lua, elem);
		}
		return tbl;
	}
	case script::ScriptValue::Type::Object: {
		sol::table tbl = lua.create_table(0, static_cast<int>(value.objectVal.size()));
		for (const auto& [k, v] : value.objectVal) {
			tbl[k] = toLuaObject(lua, v);
		}
		return tbl;
	}
	case script::ScriptValue::Type::Callable: {
		// Wrap C++ callable as Lua function
		return sol::make_object(lua, [callable = value.callableVal](sol::variadic_args va) -> sol::object {
			std::vector<script::ScriptValue> args;
			args.reserve(va.size());
			sol::state_view lua(va.lua_state());
			for (const auto& a : va) {
				args.push_back(toScriptValue(sol::object(a)));
			}

			script::ScriptValue result = callable(args);
			return toLuaObject(lua, result);
		});
	}
	}
	return sol::make_object(lua, sol::nil);
}

script::ScriptValue toScriptValue(const sol::object& obj) {
	if (!obj.valid()) {
		return script::ScriptValue::null();
	}

	switch (obj.get_type()) {
	case sol::type::nil:
		return script::ScriptValue::null();
	case sol::type::boolean:
		return script::ScriptValue::fromBool(obj.as<bool>());
	case sol::type::number: {
		// Push onto the stack, then check with lua_isinteger
		lua_State* L = obj.lua_state();
		obj.push(L);
		bool isInt = lua_isinteger(L, -1) != 0;
		if (isInt) {
			int64_t val = lua_tointeger(L, -1);
			lua_pop(L, 1);
			return script::ScriptValue::fromInt(val);
		}
		double val = lua_tonumber(L, -1);
		lua_pop(L, 1);
		return script::ScriptValue::fromFloat(val);
	}
	case sol::type::string:
		return script::ScriptValue::fromString(obj.as<std::string>());
	case sol::type::table:
		return tableToScriptValue(obj.as<sol::table>());
	default: {
		// Check if callable (function or cxxfunction)
		if (obj.valid() && (obj.get_type() == sol::type::function || obj.is<sol::function>())) {
			// Wrap Lua function as ScriptValue callable (NOT thread-safe)
			// Hold a protected_function explicitly: sol::function defaults to the
			// protected variant only when SOL_SAFE_FUNCTION_OBJECTS is on (Debug,
			// NDEBUG off); in Release, a Lua error propagates to the caller as a C++
			// exception. Pin the protected variant so both build flavors share one
			// contract.
			sol::protected_function func = obj;
			return script::ScriptValue::fromCallable([func](const std::vector<script::ScriptValue>& args) -> script::ScriptValue {
				std::vector<sol::object> luaArgs;
				luaArgs.reserve(args.size());
				sol::state_view lua(func.lua_state());
				for (const auto& arg : args) {
					luaArgs.push_back(toLuaObject(lua, arg));
				}

				auto result = func(sol::as_args(luaArgs));
				if (result.valid()) {
					return toScriptValue(result.get<sol::object>());
				}
				return script::ScriptValue::null();
			}, false);  // Lua callables are NOT thread-safe
		}
		return script::ScriptValue::null();
	}
	}
}

script::ScriptValue tableToScriptValue(const sol::table& tbl) {
	// Distinguish arrays from objects: check for consecutive integer keys starting at 1
	bool isArray = true;
	int maxIndex = 0;

	for (const auto& [key, _] : tbl) {
		if (key.get_type() == sol::type::number) {
			auto maybe_k = key.as<sol::optional<int>>();
			if (maybe_k && *maybe_k > 0) {
				if (*maybe_k > maxIndex) maxIndex = *maybe_k;
			} else {
				isArray = false;
				break;
			}
		} else {
			isArray = false;
			break;
		}
	}

	if (isArray && maxIndex > 0) {
		std::vector<script::ScriptValue> arr(maxIndex);
		for (const auto& [key, val] : tbl) {
			int k = key.as<int>();
			if (k >= 1 && k <= maxIndex) {
				arr[k - 1] = toScriptValue(val);
			}
		}
		return script::ScriptValue::fromArray(std::move(arr));
	}

	// Object
	std::unordered_map<std::string, script::ScriptValue> obj;
	for (const auto& [key, val] : tbl) {
		if (key.get_type() == sol::type::string) {
			obj[key.as<std::string>()] = toScriptValue(val);
		}
	}
	return script::ScriptValue::fromObject(std::move(obj));
}

} // namespace lua
} // namespace wingman
