find_package(GTest CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

add_executable(agent_tests
    agent_config_test.cpp
    agent_loopback_test.cpp
    agent_lifecycle_test.cpp
    cli_test.cpp
    # mcp end-to-end (in-process leg cross-platform; POSIX real child process leg checks stdout purity)
    mcp_e2e_test.cpp
    resource_pack_test.cpp
    # ResourceLoader instance interface coverage (construction probe / error callback / resource info / loadScript
    # early exit when no embedded script; PE read leg is Windows-only, structurally unreachable on Linux)
    resource_loader_interface_test.cpp
    screen_runtime_test.cpp
    screenshot_handler_test.cpp
    system_handler_test.cpp
    rpc_script_test.cpp
    rpc_event_config_test.cpp
    rpc_macro_test.cpp
    rpc_system_test.cpp
    rpc_loopback_test.cpp
    update_handler_test.cpp
    # StandaloneMode coverage gaps (idempotent start / directory creation failure, autoStart wiring and empty-string
    # output callback skip, current state-mapping pins, zero bulk count for idle scripts, desynced-manager fallback,
    # getConfig; pause/resume/stop success legs structurally unreachable in the state machine, documented)
    standalone_mode_coverage_test.cpp
    # notify.tray.* intent to EventBuffer bridge (prefix stripping / pass-through / idempotent install)
    notify_bridge_test.cpp
    system_event_bridge_test.cpp
    cli_test_stubs.cpp
    ../src/cli.cpp
    ../src/packer.cpp
    ../src/runtime_context.cpp
    ../src/agent.cpp
    ../src/agent_config.cpp
    ../src/standalone_mode.cpp
    ../src/local_ipc_server.cpp
    ../src/notify_bridge.cpp
    ../src/system_event_bridge.cpp
    ../src/rpc/handlers/script_handler.cpp
    ../src/rpc/handlers/system_handler.cpp
    ../src/rpc/handlers/config_handler.cpp
    ../src/rpc/handlers/screenshot_handler.cpp
    ../src/rpc/handlers/event_handler.cpp
    ../src/rpc/handlers/macro_handler.cpp
    ../src/rpc/handlers/update_handler.cpp
    ../src/commands/build_command.cpp
    ../src/commands/script_command.cpp
    ../src/commands/stop_command.cpp
    ../src/commands/crash_test_command.cpp
    # mcp command (referenced by the mcp branch of cli.cpp; missing it breaks agent_tests linking with undefined reference)
    ../src/commands/mcp_command.cpp
    ../src/resource_loader.cpp
)

# Select platform shim sources the same way as wingman-agent (agent_tests compiles ../src directly)
if(WIN32)
    target_sources(agent_tests PRIVATE ../src/platform/win/agent_platform.cpp)
else()
    target_sources(agent_tests PRIVATE ../src/platform/posix/agent_platform.cpp)
endif()

target_include_directories(agent_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/lua/include
    ${WINGMAN_GENERATED_DIR}
)

target_link_libraries(agent_tests PRIVATE
    GTest::gtest
    GTest::gtest_main
    wingman
    wingman::agentcore
    wingman::transport
    nlohmann_json::nlohmann_json
    spdlog::spdlog_header_only
)

# rpc_ipc_test script lifecycle cases need the real Lua engine (registerLuaEngine()
# self-registers into ScriptEngineFactory, same wiring as lib/wingman/tests)
if(TARGET wingman::lua)
    target_link_libraries(agent_tests PRIVATE wingman::lua)
endif()

include(GoogleTest)
gtest_discover_tests(agent_tests DISCOVERY_MODE PRE_TEST)
