# Android NDK build: libwingman_agent.so (A1 §6.2; A2 capability loop §5.6)
#
# Invoked by AGP externalNativeBuild, with the vcpkg toolchain layered in via gradle
# arguments:
#   -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake
#   -DVCPKG_TARGET_TRIPLET=arm64-android
# Dependencies (vcpkg arm64-android: asio lua sol2 spdlog nlohmann-json opencv4) come
# from the same source as desktop. This directory keeps only the Android shell
# (JNI bridge + agent assembly + screenshot command):
#   libs/agentcore                       remote link (same source as the desktop runtime)
#   libs/androidagent                    ScriptRunner + script capability API + core subset
#   libs/transport                       frame protocol + outbound TCP client

cmake_minimum_required(VERSION 3.22)
project(wingman_agent LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Repo root (passed by gradle; defaults to three levels up from apps/android/cpp)
if(NOT WINGMAN_REPO_ROOT)
    get_filename_component(WINGMAN_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
endif()

find_package(sol2 CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-lua CONFIG REQUIRED)
find_package(OpenCV CONFIG REQUIRED)

# The vcpkg spdlog port hardcodes SPDLOG_FWRITE_UNLOCKED in its
# INTERFACE_COMPILE_DEFINITIONS (the glibc extension ::fwrite_unlocked), which bionic
# does not provide — strip the macro on Android so spdlog falls back to std::fwrite
# (semantically equivalent)
foreach(_spd_target spdlog::spdlog spdlog::spdlog_header_only)
    if(TARGET ${_spd_target})
        get_target_property(_spd_defs ${_spd_target} INTERFACE_COMPILE_DEFINITIONS)
        if(_spd_defs)
            list(REMOVE_ITEM _spd_defs SPDLOG_FWRITE_UNLOCKED)
            set_target_properties(${_spd_target} PROPERTIES INTERFACE_COMPILE_DEFINITIONS "${_spd_defs}")
        endif()
    endif()
endforeach()

# transport (standalone library with its own thin platform layer, §8.4; Android uses the
# socket_compat POSIX branch)
# agentcore asserts that transport is added before itself
set(BUILD_TRANSPORT_TESTS OFF)
add_subdirectory("${WINGMAN_REPO_ROOT}/libs/transport" transport_build)
add_subdirectory("${WINGMAN_REPO_ROOT}/libs/agentcore" agentcore_build)
add_subdirectory("${WINGMAN_REPO_ROOT}/libs/androidagent" androidagent_build)

add_library(wingman_agent SHARED
    jni_bridge.cpp
    agent/android_agent.cpp
    agent/android_screenshot.cpp
)

target_include_directories(wingman_agent PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(wingman_agent PRIVATE
    wingman::agentcore
    wingman::androidagent
    wingman::transport
    sol2::sol2
    unofficial::lua::lua
    spdlog::spdlog_header_only
    nlohmann_json::nlohmann_json
    opencv_core
    opencv_imgproc
    opencv_imgcodecs
)

target_compile_options(wingman_agent PRIVATE -Wall -Wextra)
