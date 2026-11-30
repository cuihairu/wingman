# Core Library Tests

if(BUILD_CORE_TESTS)
    enable_testing()

    # Code coverage option
    option(CODE_COVERAGE "Enable code coverage" OFF)

    find_package(GTest CONFIG REQUIRED)
    message(STATUS "Using GTest from vcpkg")

    add_executable(core_tests
        kvstore_test.cpp
        trigger_test.cpp
        recorder_test.cpp
        screen_test.cpp
        input_test.cpp
        vision_test.cpp
        vision_module_test.cpp
        window_test.cpp
        human_test.cpp
        clipboard_test.cpp
        filewatcher_test.cpp
        ipc_test.cpp
        json_test.cpp
        node_status_test.cpp
        component_test.cpp
        event_bus_test.cpp
        event_test.cpp
        event_module_test.cpp
        event_module_test_callback.cpp
        event_module_test_json.cpp
        event_module_test_exception.cpp
        event_module_test_listener.cpp
        task_module_test.cpp
        task_retry_test.cpp
        task_coverage_test.cpp
        task_pause_test.cpp
        notify_module_test.cpp
        orchestration_module_test.cpp
        orchestration_dependency_test.cpp
        orchestration_condition_test.cpp
        orchestration_parallel_test.cpp
        orchestration_flow_test.cpp
        workflow_ledger_test.cpp
        fsm_module_test.cpp
        fsm_guard_test.cpp
        fsm_json_test.cpp
        timer_module_test.cpp
        behavior_tree_test.cpp
        config_test.cpp
        verification_test.cpp
        game_profile_test.cpp
        script_modules_test.cpp
        security_test.cpp
        ipc_factory_test.cpp
        storage_test.cpp
        extra_modules_test.cpp
        script_manager_value_test.cpp
        script_manager_query_test.cpp
        script_manager_load_test.cpp
        script_manager_config_test.cpp
        script_manager_exec_test.cpp
        http_test.cpp
        update_test.cpp
        update_poller_test.cpp
        ui_automation_test.cpp
        ml_test.cpp
        ocr_test.cpp
        script_function_test.cpp
        script_data_test.cpp
        script_action_test.cpp
        script_ui_test.cpp
        script_bt_test.cpp
        script_module_flow_test.cpp
        game_profile_io_test.cpp
        tcp_channel_test.cpp
        trigger_engine_test.cpp
        image_analyzer_test.cpp
        db_module_test.cpp
        ini_module_test.cpp
        file_module_test.cpp
        hotkey_test.cpp
        crypt_test.cpp
        rpc_test.cpp
        glue_modules_coverage_test.cpp
        app_paths_test.cpp
    )

    # transport/inbox glue coverage tests compile cross-platform (since 2026-11-08):
    # the module bodies have zero platform divergence (asio semantics), and after
    # port selection switched to an asio acceptor they no longer depend on POSIX
    # sockets — so the Windows CI coverage scope (codecov is the only data source)
    # gains both module bodies
    target_sources(core_tests PRIVATE transport_inbox_coverage_test.cpp)
    target_sources(core_tests PRIVATE inbox_downlink_coverage_test.cpp)

    # Unix domain socket channel and posix TriggerManager branch tests compile
    # only on non-Windows platforms (the former depends on the POSIX socket API;
    # the latter targets posix_trigger.cpp implementation behavior and the tests
    # include unistd.h/access — moved into this gate after the 2026-09-22
    # Windows CI compile failure)
    if(NOT WIN32)
        target_sources(core_tests PRIVATE unix_socket_channel_test.cpp)
        target_sources(core_tests PRIVATE trigger_posix_coverage_test.cpp)
        # tcp_channel real socket error paths (bind failure / bad-frame injection /
        # send after RST; POSIX primitives)
        target_sources(core_tests PRIVATE tcp_channel_e2e_coverage_test.cpp)
        # posix_process full chain (fork/exec + /proc traversal + signal kill; POSIX-only implementation)
        target_sources(core_tests PRIVATE posix_process_coverage_test.cpp)
    endif()

    # SystemWatcher unified event source (real child processes drive the
    # started/exited diff; cross-platform compile since 2026-11-08 — the controlled
    # child was switched to a per-platform branch factory, Linux = uniquely named
    # shebang script, Windows = a copy of ping.exe with a unique name and -n self-exit)
    target_sources(core_tests PRIVATE system_watcher_test.cpp)

    # hotkey/systemwatch script-bridge gap coverage compiled cross-platform
    # (advanced 2026-11-12 as a coverage shortcoming): argument validation/gating/
    # bookkeeping are identical on all platforms, and callback bodies that trigger
    # platform branches are kept inside the file (process leg cross-platform, X11
    # leg #ifdef __linux__ + runtime skip without X) — same precedent as
    # system_watcher_test.cpp; Windows CI (codecov is the only data source) needs
    # it compiled in
    target_sources(core_tests PRIVATE hotkey_module_test.cpp)
    target_sources(core_tests PRIVATE systemwatch_module_test.cpp)

    # MCP stdio server (the mcp subcommand's protocol layer + 7-tool surface):
    # protocol matrix / frame loopback / mock-injected tool surface are identical
    # on all platforms; the script leg uses registerLuaEngine (propagated via
    # wingman PUBLIC-defining WINGMAN_HAS_LUA); the UIA production facade leg is
    # kept inside the file under #ifndef _WIN32
    target_sources(core_tests PRIVATE mcp_server_test.cpp)

    if(NOT WIN32)
        # filewatcher script-bridge wired to the real thing (a real inotify directory
        # drives changed callbacks / event surface / path bookkeeping; inotify
        # backend thread + POSIX primitives; in-file #ifdef __linux__ as double insurance)
        target_sources(core_tests PRIVATE filewatcher_module_test.cpp)
    endif()

    # Linux X11 platform integration tests (X11 linking comes transitively via
    # wingman PUBLIC; tests skip themselves at runtime without X)
    if(UNIX AND NOT APPLE)
        target_sources(core_tests PRIVATE
            platform_x11_screen_test.cpp
            platform_x11_input_test.cpp
            platform_x11_clipboard_test.cpp
            platform_x11_window_test.cpp
            platform_x11_wm_test.cpp
            platform_x11_inotify_test.cpp)
        # XRecord forward-recording end-to-end (runs on a real desktop X server;
        # under Xvfb EnableContext necessarily fails and the test skips itself —
        # see the top comment of recorder_x11_e2e_test.cpp)
        target_sources(core_tests PRIVATE recorder_x11_e2e_test.cpp)
        # MacroRecorder platform-agnostic state machine (recordEvent injected
        # manually, no XRecord dependency)
        target_sources(core_tests PRIVATE recorder_offline_test.cpp)
        # Clipboard platform-chain fault injection (bad-DISPLAY uninitialized
        # contract / pipe EMFILE / fork EAGAIN; x11_clipboard.cpp is only compiled
        # for Linux, and all injection points are POSIX primitives)
        target_sources(core_tests PRIVATE clipboard_fault_coverage_test.cpp)
    endif()

    # smart_trigger tests were previously mis-gated on WIN32 (the tests only use
    # wingman's cross-platform abstractions, no Windows API), leaving Linux
    # coverage missing this file for a long time — lifted 2026-09-22
    target_sources(core_tests PRIVATE smart_trigger_test.cpp)
    # misc_modules (smarttrigger/bt/node/ocr glue) gap coverage
    target_sources(core_tests PRIVATE misc_modules_coverage_test.cpp)
    # db_module (open/execute/query/table_*/query_* glue and handle-guard branches) coverage
    target_sources(core_tests PRIVATE db_module_glue_coverage_test.cpp)
    # db_module deep coverage (open failure / bad SQL / nested transaction defenses, table/query_close lifecycle)
    target_sources(core_tests PRIVATE db_deep_coverage_test.cpp)
    # ini escape matrix / malformed-line tolerance / defense-branch coverage
    target_sources(core_tests PRIVATE ini_branch_coverage_test.cpp)
    # trigger list serialization full enumeration (all triggerTypeToString/actionTypeToString cases + invalid-enum fallback)
    target_sources(core_tests PRIVATE trigger_list_serialization_test.cpp)
    # timer setTimeout/setInterval equivalent entries + system getCpuUsage/getDiskInfo with args / fake-xrandr display parsing + human setConfig generic entry
    target_sources(core_tests PRIVATE timer_system_glue_coverage_test.cpp)
    # crypto/clipboard/macro glue coverage
    target_sources(core_tests PRIVATE small_modules_coverage_test.cpp)
    # team_module (vote/broadcast/status-report/event-subscription glue branches) coverage
    target_sources(core_tests PRIVATE team_module_glue_coverage_test.cpp)
    # script_manager real execution path coverage (engine creation / output routing /
    # timeout / event dispatch).
    # The engine self-registers into ScriptEngineFactory via libs/lua's
    # registerLuaEngine(); runtime links and calls it in main — the test process
    # likewise needs to link wingman::lua
    target_sources(core_tests PRIVATE script_manager_exec_coverage_test.cpp)
    # LuaScriptEngine gap coverage (sandboxed/non-sandboxed initialization, require
    # hook, executeFile/executeString success-failure, full callFunction chain,
    # registerModule-registered functions invoked from Lua and exception
    # propagation, global round-trip, sandbox toggle semantics, print capture contract)
    target_sources(core_tests PRIVATE lua_script_engine_test.cpp)
    # lua_marshal gap coverage (ScriptValue<->sol::object two-way conversion:
    # scalar/container/nested round-trips, lua_isinteger integer-ness split, table
    # array-vs-object discrimination matrix, two-way callable wrapping and argument
    # marshaling, userdata falling back to null)
    target_sources(core_tests PRIVATE lua_marshal_test.cpp)
    # script_manager config-load and hot-reload check coverage (non-object JSON root
    # rejection / early exit with autoReload off / stat failure after script file deletion)
    target_sources(core_tests PRIVATE script_manager_config_reload_test.cpp)
    # script_module glue full chain (a real ScriptManager injected with the 12 wingman.script.* functions)
    target_sources(core_tests PRIVATE script_module_glue_coverage_test.cpp)
    # filewatcher/clipboard/verification/ml/game_profile glue gap coverage
    target_sources(core_tests PRIVATE module_glue_gaps_coverage_test.cpp)
    # smart_trigger real trigger path coverage (an always-true condition drives executeActions/maxTriggers/fast-exit)
    target_sources(core_tests PRIVATE smart_trigger_triggerpath_coverage_test.cpp)
    # misc uia/node/bt gap coverage (Linux stub find paths, bt state mapping tick, node heartbeat)
    target_sources(core_tests PRIVATE misc_uia_node_coverage_test.cpp)
    # uia find family / element OO-method failure branches / event-listener gating
    # coverage (find_*/from_*/tree empty paths without a backend; a fake _handle
    # object drives uiaGetElement into the invalid-handle -> false/null branches;
    # rejection of non-thread-safe callables + the uia.error event)
    target_sources(core_tests PRIVATE misc_uia_coverage_test.cpp)
    # vision.aiSetup validation matrix / aiSetupLocal / aiLocate / aiElements
    # coverage (instant-rejection surface of an unreachable local provider;
    # the aiSetup success path purely stores config, no network)
    target_sources(core_tests PRIVATE vision_ai_setup_coverage_test.cpp)
    # module_helpers tensor conversion layer gap coverage (full round-trip matrix
    # of 11 dtypes, type-name parsing, spec error matrix, shape default/explicit
    # semantics, unknown-dtype fallback)
    target_sources(core_tests PRIVATE module_helpers_tensor_test.cpp)
    # EventHub defense-branch coverage (empty/overlong type, overlong subscriber name, per-event subscription cap)
    target_sources(core_tests PRIVATE batch11_event_coverage_test.cpp)
    # Batch 11 glue coverage (team empty state / macro full family / task async /
    # inbox report / BMP parsing and save failure branches); the team empty-state
    # test detects the process-level singleton precondition via teamId and
    # GTEST_SKIPs when it does not hold (gtest in a single process runs in
    # registration order, so the precondition only holds in isolated processes)
    target_sources(core_tests PRIVATE batch11_glue_coverage_test.cpp)
    if(TARGET wingman::lua)
        target_link_libraries(core_tests PRIVATE wingman::lua)
        message(STATUS "Core tests: linking wingman::lua for script execution tests")
    endif()

    target_include_directories(core_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/lua/include
    )

    target_link_libraries(core_tests PRIVATE
        GTest::gtest
        GTest::gtest_main
        wingman
    )

    if(TARGET wingman::python)
        target_link_libraries(core_tests PRIVATE wingman::python)
        target_compile_definitions(core_tests PRIVATE WINGMAN_ENABLE_PYTHON)
    endif()

    # Propagate vision/OCR/ML compile definitions from parent library
    if(WINGMAN_HAS_OPENCV)
        target_compile_definitions(core_tests PRIVATE WINGMAN_ENABLE_VISION)
        # performance.cpp has only the OpenCV variant (no stub), so its tests
        # likewise compile only when OpenCV is present
        target_sources(core_tests PRIVATE performance_test.cpp)
        # fastFindImage pyramid path (buildPyramid/pyramidMatch) coverage: a
        # >50x50 template drives the useImagePyramids branch; a real screen crop
        # as template tests hit refinement, synthetic noise tests the top-level
        # no-match early exit
        target_sources(core_tests PRIVATE perf_pyramid_coverage_test.cpp)
        # vision_ai parser assertions do not hold in stub builds (parse always
        # yields an empty box), so gate it the same way
        target_sources(core_tests PRIVATE vision_ai_test.cpp)
        message(STATUS "Core tests: WINGMAN_ENABLE_VISION defined")
    endif()

    # update_test's file:// end-to-end section compiles under the same condition
    # as the wingman library (WINGMAN_HAS_CURL is propagated from lib/wingman as a
    # CACHE INTERNAL variable, see its CMakeLists)
    if(WINGMAN_HAS_CURL)
        target_compile_definitions(core_tests PRIVATE WINGMAN_HAS_CURL)
        message(STATUS "Core tests: WINGMAN_HAS_CURL defined")
    endif()

    # Apply coverage options (must be after target creation)
    if(CODE_COVERAGE)
        message(STATUS "Code coverage enabled")

        # GCC/Clang coverage flags
        if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(core_tests PRIVATE --coverage)
            target_link_options(core_tests PRIVATE --coverage)
        # MSVC coverage flags
        elseif(MSVC)
            target_compile_options(core_tests PRIVATE /profile)
            target_link_options(core_tests PRIVATE /PROFILE)
        endif()
    endif()

    # Register tests
    include(GoogleTest)
    gtest_discover_tests(core_tests DISCOVERY_MODE PRE_TEST)

    message(STATUS "Core tests enabled")
endif()
