# Python Library Tests
#
# The three test targets are tiered by "whether an interpreter is required":
#   - python_name_conversion_tests: pure camelToSnake function, no CPython startup;
#   - python_marshal_tests: ScriptValue <-> py::object bidirectional conversion, real interpreter;
#   - python_engine_tests: engine lifecycle / execution / sandbox, real interpreter.
# The latter two link the wingman_python static library + pybind11.embed (embedded CPython),
# all targets depend on the WINGMAN_ENABLE_PYTHON switch.

if(BUILD_PYTHON_TESTS)
    enable_testing()

    # find GoogleTest (CONFIG mode provided by vcpkg)
    find_package(GTest CONFIG REQUIRED)

    include(GoogleTest)

    # pure function: name conversion (no interpreter startup)
    add_executable(python_name_conversion_tests
        python_name_conversion_test.cpp
    )
    target_include_directories(python_name_conversion_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    target_link_libraries(python_name_conversion_tests PRIVATE
        wingman::python
        GTest::gtest
        GTest::gtest_main
    )
    gtest_discover_tests(python_name_conversion_tests DISCOVERY_MODE PRE_TEST)
    message(STATUS "Python name conversion tests enabled")

    # common link surface for interpreter-level tests: embedding CPython requires pybind11::embed
    # (which transitively depends on Python3::Python); GTest does not use gtest_main (the main function
    # creates its own interpreter Environment)
    add_executable(python_marshal_tests
        python_marshal_test.cpp
    )
    target_include_directories(python_marshal_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    target_link_libraries(python_marshal_tests PRIVATE
        wingman::python
        pybind11::embed
        GTest::gtest
    )
    gtest_discover_tests(python_marshal_tests DISCOVERY_MODE PRE_TEST)
    message(STATUS "Python marshal tests enabled")

    add_executable(python_engine_tests
        python_engine_test.cpp
    )
    target_include_directories(python_engine_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
    )
    target_link_libraries(python_engine_tests PRIVATE
        wingman::python
        pybind11::embed
        GTest::gtest
    )
    gtest_discover_tests(python_engine_tests DISCOVERY_MODE PRE_TEST)
    message(STATUS "Python engine tests enabled")
endif()
