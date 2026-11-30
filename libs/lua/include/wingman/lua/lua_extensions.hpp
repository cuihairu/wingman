#pragma once

#include "lua_bindings.hpp"
#include "wingman/http.hpp"
#include "wingman/json.hpp"
#include "wingman/kvstore.hpp"

namespace wingman::lua {

// HTTP module
namespace http {

int get(lua_State* L);
int post(lua_State* L);
int postForm(lua_State* L);
int put(lua_State* L);
int del(lua_State* L);

} // namespace http

// JSON module
namespace json {

int decode(lua_State* L);
int encode(lua_State* L);
int null(lua_State* L);

} // namespace json

// KV storage module
namespace kv {

int set(lua_State* L);
int get(lua_State* L);
int del(lua_State* L);
int exists(lua_State* L);
int expire(lua_State* L);
int ttl(lua_State* L);
int incr(lua_State* L);

int hset(lua_State* L);
int hget(lua_State* L);
int hgetall(lua_State* L);
int hdel(lua_State* L);
int hexists(lua_State* L);
int hkeys(lua_State* L);

int lpush(lua_State* L);
int rpush(lua_State* L);
int lpop(lua_State* L);
int rpop(lua_State* L);
int llen(lua_State* L);
int lrange(lua_State* L);

} // namespace kv

// Register extension modules (requires a lua_State argument)
void registerHttpModule(lua_State* L);
void registerJsonModule(lua_State* L);
void registerKvModule(lua_State* L);

} // namespace wingman::lua
