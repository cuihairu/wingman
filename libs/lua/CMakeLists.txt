cmake_minimum_required(VERSION 3.20)

# ========== wingman::lua ==========
# Lua engine + sol2 bindings + EmmyLua debugger integration

project(wingman_lua LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find dependencies
# sol2 is a header-only library; it links Lua automatically
find_package(sol2 CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

message(STATUS "Found sol2 for Lua bindings")

# ========== Sources ==========
set(LUA_SOURCES
    src/lua_engine.cpp
    src/lua_marshal.cpp
    src/lua_script_engine.cpp
    # src/lua_bindings.cpp  # TODO: needs additional headers
    # src/lua_extensions.cpp  # TODO: needs additional headers
    # src/script_manager.cpp  # TODO: depends on lua_bindings
)

# Only validate source files at configure time; never write placeholder implementations into the source directory.
foreach(src ${LUA_SOURCES})
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${src}")
        message(FATAL_ERROR "Required Lua source file not found: ${src}")
    endif()
endforeach()

# ========== Create library ==========
add_library(wingman_lua STATIC ${LUA_SOURCES})

# Include directories
target_include_directories(wingman_lua PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

# Linked libraries - PUBLIC so dependencies propagate to targets using wingman_lua
# sol2 is header-only and handles Lua linking automatically
target_link_libraries(wingman_lua PUBLIC
    sol2::sol2
    spdlog::spdlog_header_only
    nlohmann_json::nlohmann_json
    wingman
)

# Export the library
add_library(wingman::lua ALIAS wingman_lua)

# EmmyLua debugging: emmy_core is loaded at runtime via require from Lua
# (lookup order: <exe-dir>/emmy/emmy_core.dll → WINGMAN_EMMY_PATH);
# no build-time switches at all.

# ========== Compile options ==========
target_compile_features(wingman_lua PUBLIC cxx_std_23)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(wingman_lua PRIVATE /W4)
else()
    target_compile_options(wingman_lua PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ========== Tests ==========
option(BUILD_LUA_TESTS "Build lua library tests" OFF)
if(BUILD_LUA_TESTS)
    add_subdirectory(tests)
endif()
