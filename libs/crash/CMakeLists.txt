cmake_minimum_required(VERSION 3.20)

# ========== wingman::crash ==========
# Crashpad client wrapper: zero platform macros, path derivation left to the caller (see include/wingman/crash/crash.hpp)

project(wingman_crash LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(wingman_crash STATIC
    src/crash_client.cpp
)

target_include_directories(wingman_crash PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# crashpad_client carries PUBLIC includes (mini_chromium/crashpad source
# roots) and the crashpad-side link, propagated to consumers (the runtime);
# the WINGMAN_HAS_CRASHPAD gate propagates too - call sites compile to empty
# implementations when this library is not linked.
target_link_libraries(wingman_crash PUBLIC crashpad_client)
target_compile_definitions(wingman_crash PUBLIC WINGMAN_HAS_CRASHPAD)

add_library(wingman::crash ALIAS wingman_crash)

target_compile_features(wingman_crash PUBLIC cxx_std_23)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(wingman_crash PRIVATE /W4 /utf-8 /EHsc)
else()
    target_compile_options(wingman_crash PRIVATE -Wall -Wextra -Wpedantic)
endif()
