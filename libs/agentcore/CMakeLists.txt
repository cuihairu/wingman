# ========== wingman::agentcore ==========
#
# Agent link core (shared layer above transport, below applications):
#   - RemoteClient      Outbound long-lived TCP connection: register/heartbeat/
#                       reconnect backoff/bounded outbox/command dispatch
#   - ProxyTunnel       Proxy data plane: raw TCP dial branch of proxy.* Notify
#                       (dial only, never listens)
#   - RemoteClientConfig Remote link configuration (sunk from apps/agent/config.hpp)
#   - EventBuffer       Local UI event buffer (events.drain pull model)
#
# Consumers: apps/agent (desktop) and apps/android (NDK, source-level subset of
# the C++ core).
# Dependency constraint: must not depend on lib/wingman itself (the Android
# build does not pull in core, see apps/android/cpp/CMakeLists.txt); only
# transport + vcpkg third-party libraries are allowed.
# The namespace stays wingman::runtime (consistent with docs and existing callers).

cmake_minimum_required(VERSION 3.20)
project(wingman_agentcore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# transport must be add_subdirectory'd by the consumer first (both the root
# CMakeLists and apps/android/cpp already do); here we only assert the target exists.
if(NOT TARGET wingman_transport)
    message(FATAL_ERROR "wingman_agentcore requires wingman_transport target; add_subdirectory(libs/transport) first")
endif()

set(AGENTCORE_SOURCES
    src/remote_client.cpp
    src/proxy_tunnel.cpp
    src/event_buffer.cpp
    src/hmac_sha256.cpp
)

# Platform thin layer (hostname lookup): platform branches converge into
# directory-level source selection; the thin layer implementation and call
# sites carry zero platform macros (thin-layer discipline, see
# docs/platform-abstraction-design.md §8)
if(WIN32)
    list(APPEND AGENTCORE_SOURCES src/platform/win/host_info.cpp)
else()
    list(APPEND AGENTCORE_SOURCES src/platform/posix/host_info.cpp)
endif()

add_library(wingman_agentcore STATIC ${AGENTCORE_SOURCES})
add_library(wingman::agentcore ALIAS wingman_agentcore)

target_include_directories(wingman_agentcore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
# Platform-private headers (src/platform/) visible to this target only
target_include_directories(wingman_agentcore PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(wingman_agentcore PUBLIC
    wingman::transport
    spdlog::spdlog_header_only
    nlohmann_json::nlohmann_json
)

target_compile_features(wingman_agentcore PUBLIC cxx_std_23)

# ========== Tests ==========
option(BUILD_AGENTCORE_TESTS "Build agentcore library tests" OFF)
if(BUILD_AGENTCORE_TESTS)
    add_subdirectory(tests)
endif()
