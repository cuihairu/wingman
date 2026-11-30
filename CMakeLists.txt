cmake_minimum_required(VERSION 3.20)
project(Wingman VERSION 0.1.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Strict standards mode: with GNU extensions (gnu++23) GCC/Clang predefine
# linux/unix macros, which break namespace wingman::platform::linux (guard in
# lib/wingman/src/platform/linux/strict_std.hpp, spec in
# docs/platform-abstraction-design.md §8.2).
set(CMAKE_CXX_EXTENSIONS OFF)

# Use static runtime libraries (matches vcpkg x64-windows-static)
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # Ensure all targets use static runtime libraries
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /MT")
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} /MTd")
endif()

# Add UTF-8 compiler flag (MSVC only)
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(/utf-8)
endif()

# Add WIN32_LEAN_AND_MEAN to avoid WinSock conflicts
add_compile_definitions(WIN32_LEAN_AND_MEAN)

# Add NOMINMAX to avoid min/max macro conflicts
add_compile_definitions(NOMINMAX)

# ========== vcpkg integration ==========
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE OR NOT CMAKE_TOOLCHAIN_FILE MATCHES "vcpkg[\\\\/]scripts[\\\\/]buildsystems[\\\\/]vcpkg\\.cmake$")
    message(FATAL_ERROR "This project requires the vcpkg toolchain. Configure CMake with -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake")
endif()
message(STATUS "Using vcpkg toolchain: ${CMAKE_TOOLCHAIN_FILE}")

# ========== Build options ==========
option(WINGMAN_BUILD_TESTS "Build tests" OFF)
option(WINGMAN_ENABLE_OCR "Enable OCR support (requires Tesseract)" OFF)  # off by default
option(WINGMAN_ENABLE_ML "Enable ML/AI support (requires ONNX Runtime)" OFF)  # off by default
option(WINGMAN_ENABLE_PYTHON "Enable Python scripting engine (requires CPython + pybind11)" OFF)
option(WINGMAN_COMPAT_BUILD "Build only portable compatibility targets" OFF)

# ========== New architecture options ==========
option(WINGMAN_BUILD_AGENT "Build new Agent (multi-module)" ON)
option(WINGMAN_BUILD_TRANSPORT "Build transport module" ${WINGMAN_BUILD_AGENT})
option(WINGMAN_BUILD_CORE "Build core wingman library" ${WINGMAN_BUILD_AGENT})
option(WINGMAN_BUILD_LUA "Build Lua module" ${WINGMAN_BUILD_AGENT})
option(WINGMAN_BUILD_DESKTOP "Build desktop agent app" ${WINGMAN_BUILD_AGENT})

if(WINGMAN_BUILD_DESKTOP)
    if(NOT WINGMAN_BUILD_CORE)
        message(FATAL_ERROR "WINGMAN_BUILD_DESKTOP=ON requires WINGMAN_BUILD_CORE=ON")
    endif()
    if(NOT WINGMAN_BUILD_TRANSPORT)
        message(FATAL_ERROR "WINGMAN_BUILD_DESKTOP=ON requires WINGMAN_BUILD_TRANSPORT=ON")
    endif()
endif()

# ========== Test options ==========
# Crashpad crash collection: this batch enables it on Linux only by default
# (real-machine validation round); Windows/macOS build code is in place but
# off by default, to be enabled in a dedicated validation round.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(WINGMAN_CRASHPAD_DEFAULT ON)
else()
    set(WINGMAN_CRASHPAD_DEFAULT OFF)
endif()
option(WINGMAN_ENABLE_CRASHPAD "Enable Crashpad crash reporting (handler + client libs)" ${WINGMAN_CRASHPAD_DEFAULT})

option(BUILD_CLIENT_TESTS "Build runtime app tests" OFF)
option(BUILD_CORE_TESTS "Build core library tests" OFF)
option(BUILD_TRANSPORT_TESTS "Build transport library tests" OFF)
option(BUILD_AGENTCORE_TESTS "Build agentcore library tests" OFF)
option(BUILD_LUA_TESTS "Build lua library tests" OFF)
option(BUILD_PYTHON_TESTS "Build python library tests" OFF)

# WINGMAN_BUILD_TESTS acts as the top-level switch for the standard C++ test suites.
# Lua tests remain opt-in because they are usually only needed when validating Lua bindings directly.
if(WINGMAN_BUILD_TESTS)
    if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_DESKTOP)
        set(BUILD_CLIENT_TESTS ON CACHE BOOL "Build runtime app tests" FORCE)
        set(WINGMAN_BUILD_CLIENT_TESTS ON CACHE BOOL "Build agent tests" FORCE)
    endif()
    if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_CORE)
        set(BUILD_CORE_TESTS ON CACHE BOOL "Build core library tests" FORCE)
    endif()
    if(WINGMAN_BUILD_TRANSPORT)
        set(BUILD_TRANSPORT_TESTS ON CACHE BOOL "Build transport library tests" FORCE)
    endif()
    if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_DESKTOP)
        set(BUILD_AGENTCORE_TESTS ON CACHE BOOL "Build agentcore library tests" FORCE)
    endif()
    if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_ENABLE_PYTHON)
        set(BUILD_PYTHON_TESTS ON CACHE BOOL "Build python library tests" FORCE)
    endif()
endif()

if(BUILD_CLIENT_TESTS)
    set(WINGMAN_BUILD_CLIENT_TESTS ON CACHE BOOL "Build agent tests" FORCE)
endif()

if(WINGMAN_BUILD_TESTS OR BUILD_CLIENT_TESTS OR BUILD_CORE_TESTS OR BUILD_TRANSPORT_TESTS OR
   BUILD_AGENTCORE_TESTS OR BUILD_LUA_TESTS OR BUILD_PYTHON_TESTS)
    enable_testing()
endif()

# ========== Top-level dependencies (used by the top level only) ==========

# Test dependencies - GTest is found separately in each test subdirectory
# so the main configure stage does not fail when GTest is absent

# OCR support
if(WINGMAN_ENABLE_OCR AND NOT WINGMAN_COMPAT_BUILD)
    add_compile_definitions(WINGMAN_ENABLE_OCR)
    message(STATUS "OCR support enabled")
endif()

# ML/AI support
if(WINGMAN_ENABLE_ML AND NOT WINGMAN_COMPAT_BUILD)
    add_compile_definitions(WINGMAN_ENABLE_ML)
    message(STATUS "ML/AI support enabled")
endif()

# ========== Version info ==========
# Build suffix injected by CI (build-scripts/ci/configure-unix.sh:45 /
# configure-windows.ps1:66 pass -DWINGMAN_VERSION_SUFFIX=; nightly looks like
# 2026.10.02-nightly; release builds pass nothing). This variable previously
# had no consumer and the suffix was silently dropped, so --version and the
# startup log reported a plain 0.1.0 for every nightly.
set(WINGMAN_VERSION_SUFFIX "" CACHE STRING "Build version suffix (e.g. 2026.10.02-nightly); empty for release builds")
set(WINGMAN_VERSION_FULL_SUFFIX "")
if(NOT WINGMAN_VERSION_SUFFIX STREQUAL "")
    set(WINGMAN_VERSION_FULL_SUFFIX "-${WINGMAN_VERSION_SUFFIX}")
endif()

set(WINGMAN_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/include" CACHE INTERNAL "Generated headers directory")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/wingman/include/wingman/version.hpp.in
    ${WINGMAN_GENERATED_DIR}/wingman/version.hpp
    @ONLY
)

# ========== Multi-module architecture ==========

# Shared library subdirectories
if(WINGMAN_ENABLE_CRASHPAD AND NOT WINGMAN_COMPAT_BUILD)
    # vcpkg dependency (zlib) and pinned submodules must be in place; fail clearly at configure time when missing
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/crashpad.cmake)
    add_subdirectory(libs/crash)
endif()

if(WINGMAN_BUILD_TRANSPORT)
    add_subdirectory(libs/transport)
endif()

if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_DESKTOP)
    add_subdirectory(libs/agentcore)
endif()

if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_LUA)
    add_subdirectory(libs/lua)
endif()

if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_ENABLE_PYTHON)
    # Python3 must be found before pybind11: when Python3_FOUND, pybind11
    # enables the new FindPython mode (reusing Python3::Python); otherwise it
    # falls back to FindPythonLibsNew, which locates the runner's preinstalled
    # CPython via PATH. That CPython's official pyconfig.h carries a bare-name
    # autolink #pragma comment(lib, "python312.lib"), causing LNK1104.
    find_package(Python3 REQUIRED COMPONENTS Interpreter Development)
    find_package(pybind11 CONFIG REQUIRED)
    add_subdirectory(libs/python)
    add_compile_definitions(WINGMAN_ENABLE_PYTHON)
    message(STATUS "Python scripting engine enabled")

    if(BUILD_PYTHON_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/python/tests/CMakeLists.txt")
        add_subdirectory(libs/python/tests)
    endif()
endif()

if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_CORE)
    add_subdirectory(lib/wingman)
endif()

if(NOT WINGMAN_COMPAT_BUILD AND WINGMAN_BUILD_DESKTOP)
    add_subdirectory(apps/agent)
elseif(WINGMAN_BUILD_DESKTOP)
    message(STATUS "Compatibility build enabled: skipping desktop agent app")
endif()

if(WINGMAN_BUILD_AGENT)
    message(STATUS "Multi-module build enabled")
endif()

# ========== Tests (new architecture) ==========
if(WINGMAN_BUILD_TESTS)
    # Per-module tests (transport, lua, proto, debug handled in their own modules)
    if(WINGMAN_BUILD_CORE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/lib/wingman/tests/CMakeLists.txt")
        add_subdirectory(lib/wingman/tests)
    endif()
endif()

# ========== Performance benchmarks ==========
option(WINGMAN_BUILD_BENCHMARKS "Build performance benchmarks" OFF)
if(WINGMAN_BUILD_BENCHMARKS AND WINGMAN_BUILD_CORE)
    add_subdirectory(lib/wingman/tests/benchmarks)
endif()

# ========== Install ==========
if(TARGET wingman-agent)
    install(TARGETS wingman-agent
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION lib
        ARCHIVE DESTINATION lib
    )
endif()

# The crashpad handler ships next to the agent (the target exists only in
# Linux crashpad builds): at runtime the agent looks for the handler in the
# argv[0] directory and FATALs at startup when missing (crashpad execv failure
# has no fallback path), so CPack packages must include it
if(TARGET crashpad_handler)
    install(TARGETS crashpad_handler RUNTIME DESTINATION bin)
endif()

# Install scripts
install(DIRECTORY build-scripts/
    DESTINATION share/wingman-agent/scripts
    FILES_MATCHING PATTERN "*.lua"
)

# Install the VSCode config package
install(DIRECTORY assets/vscode-wingman-lua/
    DESTINATION share/wingman-agent/vscode-config
)

# ========== Native packages (nightly assets) ==========
# Consumed by cpack -G DEB / -G RPM (build-agent.yml linux leg, packaging only
# for nightly); contents = the install rules above
# (/usr/bin/wingman-agent + /usr/share/wingman-agent). Artifact file names are
# assembled by CPack defaults and CI renames them to the
# wingman-agent-<version>-linux-<arch>.<ext> asset names (set() in CPackConfig
# outranks cpack -D, so naming is not overridden via the command line).
set(CPACK_PACKAGE_NAME "wingman-agent")
set(CPACK_PACKAGE_VENDOR "cuihairu")
set(CPACK_PACKAGE_CONTACT "cuihairu <chuihairu@gmail.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Wingman agent runtime")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/cuihairu/wingman")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}${WINGMAN_VERSION_FULL_SUFFIX}")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_STRIP_FILES TRUE)
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "cuihairu <chuihairu@gmail.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
# Dynamically link system X11/stdc++ libraries (vcpkg deps are static): dependencies derived automatically by dpkg-shlibdeps
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
# RPM version segments forbid '-' (version-release separator); nightly suffix becomes '_'
string(REPLACE "-" "_" WINGMAN_RPM_VERSION "${CPACK_PACKAGE_VERSION}")
set(CPACK_RPM_PACKAGE_VERSION "${WINGMAN_RPM_VERSION}")
set(CPACK_RPM_PACKAGE_LICENSE "Apache-2.0")
set(CPACK_RPM_PACKAGE_GROUP "Applications/System")
set(CPACK_RPM_PACKAGE_DESCRIPTION "Wingman agent runtime")
include(CPack)
