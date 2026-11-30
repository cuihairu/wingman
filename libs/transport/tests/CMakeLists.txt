# Transport Library Tests

if(BUILD_TRANSPORT_TESTS)
    enable_testing()

    # Locate GoogleTest (CONFIG mode provided by vcpkg)
    find_package(GTest CONFIG REQUIRED)

    # Main test executable
    add_executable(transport_tests
        transport_test.cpp
        simple_protocol_test.cpp
        stream_type_test.cpp
        stream_channel_test.cpp
        stream_manager_test.cpp
        stream_session_test.cpp
        channel_manager_test.cpp
        transport_client_server_test.cpp
    )

    target_include_directories(transport_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )

    target_link_libraries(transport_tests PRIVATE
        wingman::transport
        GTest::gtest
        GTest::gtest_main
    )

    # Register tests
    include(GoogleTest)
    gtest_discover_tests(transport_tests DISCOVERY_MODE PRE_TEST)

    message(STATUS "Transport tests enabled")
endif()
