# wingman::agentcore unit tests
# same pattern as libs/transport/tests: standalone executable + gtest_discover_tests.
find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

add_executable(agentcore_tests
    event_buffer_test.cpp
    remote_client_test.cpp
    remote_client_auth_test.cpp
    proxy_tunnel_test.cpp)

# ProxyTunnel is an internal component of RemoteClient (in the src headers);
# the tests include it directly via the source directory.
target_include_directories(agentcore_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(agentcore_tests PRIVATE
    wingman::agentcore
    GTest::gtest
    GTest::gtest_main
)

# agentcore_tests inherits the PUBLIC deps of wingman_agentcore
# (transport->asio, nlohmann_json, spdlog); no repeat find_package needed.
gtest_discover_tests(agentcore_tests DISCOVERY_MODE PRE_TEST)
