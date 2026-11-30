cmake_minimum_required(VERSION 3.20)

# ========== wingman::python ==========
# Python script engine (embedded CPython + pybind11)

project(wingman_python LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find dependencies (Python3 must come before pybind11 so pybind11 uses the new
# FindPython mode and reuses Python3::Python; otherwise FindPythonLibsNew resolves via
# PATH to the runner's preinstalled CPython, whose pyconfig.h triggers #pragma
# comment(lib) bare-name auto-linking -> LNK1104)
find_package(Python3 REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

message(STATUS "Found pybind11 for Python bindings")
message(STATUS "Python3 include: ${Python3_INCLUDE_DIRS}")
message(STATUS "Python3 libraries: ${Python3_LIBRARIES}")

# ========== sources ==========
set(PYTHON_SOURCES
    src/python_marshal.cpp
    src/python_script_engine.cpp
)

# ========== library ==========
add_library(wingman_python STATIC ${PYTHON_SOURCES})

# Include directories
target_include_directories(wingman_python PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

# Link libraries
target_link_libraries(wingman_python PUBLIC
    pybind11::pybind11
    Python3::Python
    spdlog::spdlog_header_only
    wingman
)

# Exported alias
add_library(wingman::python ALIAS wingman_python)

# ========== compile options ==========
target_compile_features(wingman_python PUBLIC cxx_std_23)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(wingman_python PRIVATE /W4 /utf-8)
else()
    target_compile_options(wingman_python PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Python requires Windows-specific compile definitions
if(WIN32)
    target_compile_definitions(wingman_python PUBLIC Py_NO_LIMIT_API)
endif()

install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/typing/
    DESTINATION python/wingman
    FILES_MATCHING
        PATTERN "*.pyi"
        PATTERN "py.typed"
)
