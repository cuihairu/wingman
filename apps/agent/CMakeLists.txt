cmake_minimum_required(VERSION 3.20)

# ========== Wingman Agent ==========
# CLI desktop agent, connects outbound to orchestrator

project(wingman_agent LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Dependencies
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# Agent source files
set(AGENT_SOURCES
    src/cli.cpp
    src/main.cpp
    src/agent.cpp
    src/standalone_mode.cpp
    src/notify_bridge.cpp
    src/system_event_bridge.cpp
    src/local_ipc_server.cpp
    src/agent_config.cpp
    src/packer.cpp
    src/resource_loader.cpp
    src/runtime_context.cpp
    src/crash_setup.cpp
    # Command implementations
    src/commands/start_command.cpp
    src/commands/stop_command.cpp
    src/commands/script_command.cpp
    src/commands/build_command.cpp
    src/commands/crash_test_command.cpp
    src/commands/mcp_command.cpp
    # RPC handlers
    src/rpc/handlers/script_handler.cpp
    src/rpc/handlers/system_handler.cpp
    src/rpc/handlers/config_handler.cpp
    src/rpc/handlers/screenshot_handler.cpp
    src/rpc/handlers/event_handler.cpp
    src/rpc/handlers/macro_handler.cpp
    src/rpc/handlers/update_handler.cpp
)

# Platform thin layer (process names / stub candidate paths): platform branches
# converge to directory-level source selection, and thin-layer implementations and
# call sites stay free of platform macros (thin-layer discipline, see
# docs/platform-abstraction-design.md §8)
if(WIN32)
    list(APPEND AGENT_SOURCES src/platform/win/agent_platform.cpp)
else()
    list(APPEND AGENT_SOURCES src/platform/posix/agent_platform.cpp)
endif()

# Create executable
add_executable(wingman-agent ${AGENT_SOURCES})

# Include directories
target_include_directories(wingman-agent PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${WINGMAN_GENERATED_DIR}
)

# Link libraries
target_link_libraries(wingman-agent PRIVATE
    wingman::agentcore
    wingman::transport
    wingman
    spdlog::spdlog_header_only
    nlohmann_json::nlohmann_json
)

if(TARGET wingman::lua)
    target_link_libraries(wingman-agent PRIVATE wingman::lua)
    target_compile_definitions(wingman-agent PRIVATE WINGMAN_HAS_LUA)
endif()

# Crashpad crash collection: link the wrapper library (the WINGMAN_HAS_CRASHPAD
# gate propagates with it), and the handler executable ships with the artifact --
# in the same directory as this executable (crash_setup resolves it relative to
# argv[0]'s directory).
if(TARGET wingman::crash)
    target_link_libraries(wingman-agent PRIVATE wingman::crash)
    add_custom_command(TARGET wingman-agent POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:crashpad_handler>
            $<TARGET_FILE_DIR:wingman-agent>/crashpad_handler
        COMMENT "Copying crashpad_handler next to wingman-agent"
        VERBATIM)
endif()

if(WINGMAN_HAS_OPENCV)
    target_compile_definitions(wingman-agent PRIVATE WINGMAN_ENABLE_VISION)
endif()

# Python engine (optional)
if(WINGMAN_ENABLE_PYTHON)
    target_link_libraries(wingman-agent PRIVATE wingman::python)
endif()

# Copy config file to output directory
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/config/agent.toml
    ${CMAKE_BINARY_DIR}/agent.toml
    COPYONLY
)

# Windows-specific configuration
if(WIN32)
    # Add resource file
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/wingman.rc")
        target_sources(wingman-agent PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/wingman.rc")
    endif()
endif()

# ========== Submodule tests ==========

option(WINGMAN_BUILD_CLIENT_TESTS "Build agent app tests" OFF)
if(WINGMAN_BUILD_CLIENT_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
