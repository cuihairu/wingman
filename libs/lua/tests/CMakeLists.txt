# Lua Library Tests

if(BUILD_LUA_TESTS)
    enable_testing()

    # Find GoogleTest
    find_package(GTest CONFIG REQUIRED)

    # Create test executables
    # script_runner_test: Android-side runner, compiled from the same source on desktop (via wingman::androidagent)
    # android_api_test: A2 script capability APIs (input/screen/vision, tested directly with a Fake bridge)
    set(LUA_TESTS_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/lua_test.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/script_runner_test.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/android_api_test.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/android_trigger_test.cpp
    )
    add_executable(lua_tests ${LUA_TESTS_SOURCES})

    # androidagent: the single build site for script_runner/android_script_api + a core subset
    if(NOT TARGET wingman_androidagent)
        add_subdirectory(${CMAKE_SOURCE_DIR}/libs/androidagent androidagent_build)
    endif()

    target_include_directories(lua_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )

    target_link_libraries(lua_tests PRIVATE
        GTest::gtest
        GTest::gtest_main
        wingman::lua
        wingman::androidagent
    )

    # android_asset_test: guard for the asset.sync cherry-pick chain (A3 device-side persistence increment).
    # A separate executable rather than part of lua_tests: wingman::lua publicly links wingman core,
    # so asset symbols would resolve from core and a trimmed cherry-pick list would stay green --
    # here we link only wingman::androidagent, forcing RpcDispatcher/asset_handler to come from the list,
    # so list regressions fail at compile/link time instead of surfacing only in nightly NDK builds.
    add_executable(android_asset_test ${CMAKE_CURRENT_SOURCE_DIR}/android_asset_test.cpp)
    target_link_libraries(android_asset_test PRIVATE
        GTest::gtest
        GTest::gtest_main
        wingman::androidagent
    )

    # Register tests
    include(GoogleTest)
    gtest_discover_tests(lua_tests DISCOVERY_MODE PRE_TEST)
    gtest_discover_tests(android_asset_test DISCOVERY_MODE PRE_TEST)

    message(STATUS "Lua tests enabled")
endif()
