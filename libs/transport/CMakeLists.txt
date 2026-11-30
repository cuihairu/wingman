cmake_minimum_required(VERSION 3.20)

# ========== wingman::transport ==========
# Layered transport architecture

project(wingman_transport LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(asio CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

# Sources
set(TRANSPORT_SOURCES
    src/session/session.cpp
    src/session/tcp_session.cpp
    src/channel/channel.cpp
    src/transport_server.cpp
    src/transport_client.cpp
    src/simple_protocol.cpp
    src/stream_channel.cpp
    src/stream_manager.cpp
)

# Create library
add_library(wingman_transport STATIC
    ${TRANSPORT_SOURCES}
)

target_include_directories(wingman_transport PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    # Public headers reference the socket compatibility thin layer
    # (src/platform/socket_compat.hpp, §8.4); BUILD_INTERFACE scoping keeps
    # the internal src tree out of install/export
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
)

target_link_libraries(wingman_transport PUBLIC asio::asio)

target_link_libraries(wingman_transport PRIVATE spdlog::spdlog_header_only)

# Windows specific
if(WIN32)
    target_link_libraries(wingman_transport PUBLIC
        ws2_32
    )
endif()

# Export the library
add_library(wingman::transport ALIAS wingman_transport)

# Compile options
target_compile_features(wingman_transport PUBLIC cxx_std_23)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(wingman_transport PRIVATE /W4 /utf-8 /EHsc)
else()
    target_compile_options(wingman_transport PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ========== Tests ==========
option(BUILD_TRANSPORT_TESTS "Build transport library tests" OFF)
if(BUILD_TRANSPORT_TESTS)
    add_subdirectory(tests)
endif()
