# ========== wingman::androidagent ==========
#
# Android agent shared subset: script_runner + android_script_api + the
# lib/wingman cherry-pick list (unique in the repo; desktop unit tests and the
# NDK build compile the same sources).
#
# Consumers:
#   - apps/android/cpp (NDK, libwingman_agent.so)
#   - libs/lua/tests (desktop same-source unit tests: script_runner_test /
#     android_api_test)
#
# lib/wingman itself does not enter the NDK build (to avoid heavyweight
# dependencies like find_package(OpenSSL REQUIRED)); the vision/bitmap/tenant
# subset is sealed by this target. In desktop builds bitmap / image_analyzer
# compile the same TUs as wingman core (identical configuration, the linker
# keeps one copy); screen.cpp is provided by this target only when the core
# target is absent.

cmake_minimum_required(VERSION 3.20)
project(wingman_androidagent LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Repo root (defaults to two levels up from this directory; the gradle side also passes it explicitly)
if(NOT WINGMAN_REPO_ROOT)
    get_filename_component(WINGMAN_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
endif()

find_package(sol2 CONFIG REQUIRED)
find_package(unofficial-lua CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# Vision provider path dependencies (aiSetup/aiLocate, AI vision section):
# HTTP = libcurl (the WINGMAN_HAS_CURL implementation in http.cpp),
# credential decryption = AES-256-GCM (crypt.cpp).
# The android vcpkg manifest must include curl/openssl
# (apps/android/cpp/vcpkg.json); missing = broken build configuration -
# fail loudly, no silent degradation.
find_package(CURL CONFIG QUIET)
find_package(OpenSSL CONFIG QUIET)
if(NOT TARGET CURL::libcurl)
    message(FATAL_ERROR "wingman_androidagent: curl not found (required for vision aiLocate HTTP; check apps/android/cpp/vcpkg.json and the vcpkg toolchain)")
endif()
if(NOT TARGET OpenSSL::Crypto)
    message(FATAL_ERROR "wingman_androidagent: openssl not found (required for aiSetup apiKeyEnc decryption; check apps/android/cpp/vcpkg.json and the vcpkg toolchain)")
endif()

# Vision branch (screen.cpp fromFile/save requires WINGMAN_ENABLE_VISION;
# the android vcpkg manifest must include opencv4, desktop auto-degrades by
# availability).
# OpenCV from non-vcpkg origins is always ignored - the detection logic stays
# consistent with lib/wingman to guarantee identical configuration for the
# duplicated TUs.
find_package(OpenCV CONFIG QUIET)
if(OpenCV_FOUND AND NOT OpenCV_DIR MATCHES "/vcpkg_installed/" AND NOT (_VCPKG_INSTALLED_DIR AND OpenCV_DIR MATCHES "^${_VCPKG_INSTALLED_DIR}/"))
    message(STATUS "Ignoring non-vcpkg OpenCV at ${OpenCV_DIR}")
    set(OpenCV_FOUND FALSE)
endif()
if(OpenCV_FOUND AND TARGET opencv_core)
    set(WINGMAN_ANDROIDAGENT_VISION TRUE)
else()
    set(WINGMAN_ANDROIDAGENT_VISION FALSE)
endif()

set(ANDROIDAGENT_SOURCES
    src/script_runner.cpp
    src/android_script_api.cpp
    src/android_trigger.cpp
    # lib/wingman cherry-pick subset (A2; docs/android-agent-design.md §5.6).
    # In desktop builds bitmap/screen/image_analyzer compile the same TUs as
    # wingman core - the OpenCV detection logic is strictly identical to core
    # (same guard as above), so configuration matches and the linker keeps one
    # copy; the NDK build has no core target, so this target provides all of them.
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/bitmap.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/platform/screen_image_codec.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/platform/screen_backend.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/vision/image_analyzer.cpp"
    # AI vision provider path: HTTP emission (WINGMAN_HAS_CURL) and credential decryption
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/http.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/crypt.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/platform/android/android_host_bridge.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/platform/android/android_capture.cpp"
    # asset.sync on-device persistence (increment after A3): RpcDispatcher +
    # asset handler
    # (dispatcher reuse: shares the same handler set as the desktop agent.cpp
    # remote channel; depends only on filesystem + crypt, zero new heavyweight
    # dependencies; the desktop-side guard case
    # libs/lua/tests/android_asset_test.cpp links only this target)
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/rpc/rpc_dispatcher.cpp"
    "${WINGMAN_REPO_ROOT}/lib/wingman/src/rpc/handlers/asset_handler.cpp"
)
if(WINGMAN_ANDROIDAGENT_VISION)
    list(APPEND ANDROIDAGENT_SOURCES
        "${WINGMAN_REPO_ROOT}/lib/wingman/src/vision_ai.cpp")
else()
    # Mirrors lib/wingman: without OpenCV, build the VisionAi stub (stub
    # semantics: locate always returns an empty box + warn), keeping the
    # aiSetup/aiLocate bindings registrable
    list(APPEND ANDROIDAGENT_SOURCES
        "${WINGMAN_REPO_ROOT}/lib/wingman/src/vision_stub.cpp")
endif()

if(ANDROID)
    # NDK assembly symbol for Screen::capture (the public-layer platform
    # section has no __ANDROID__ segment, frozen by the boundary guard; the
    # tenant TU provides it by reverse-including the public header; desktop
    # does not compile this TU)
    list(APPEND ANDROIDAGENT_SOURCES
        "${WINGMAN_REPO_ROOT}/lib/wingman/src/platform/android/android_screen.cpp")
endif()

add_library(wingman_androidagent STATIC ${ANDROIDAGENT_SOURCES})
add_library(wingman::androidagent ALIAS wingman_androidagent)

target_include_directories(wingman_androidagent PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    # wingman public headers (screen.hpp / vision/image_analyzer.hpp)
    $<BUILD_INTERFACE:${WINGMAN_REPO_ROOT}/lib/wingman/include>
    # Platform-tenant private headers (platform/android/*.hpp) are exposed
    # externally only through this target; consumers must not add include
    # paths into lib/wingman/src on their own
    $<BUILD_INTERFACE:${WINGMAN_REPO_ROOT}/lib/wingman/src>
)

if(WINGMAN_ANDROIDAGENT_VISION)
    # PUBLIC: the aiSetup/aiLocate bindings behave differently depending on
    # this macro's presence; consumers (android_api_test tiered assertions) need visibility
    target_compile_definitions(wingman_androidagent PUBLIC WINGMAN_ENABLE_VISION)
    target_link_libraries(wingman_androidagent PRIVATE
        opencv_core
        opencv_imgproc
        opencv_imgcodecs
    )
endif()

# Switch for the curl implementation section of http.cpp (same target-level definition as lib/wingman)
target_compile_definitions(wingman_androidagent PRIVATE WINGMAN_HAS_CURL)
target_link_libraries(wingman_androidagent PRIVATE
    CURL::libcurl
    OpenSSL::Crypto
)

target_link_libraries(wingman_androidagent PRIVATE
    sol2::sol2
    unofficial::lua::lua
    spdlog::spdlog_header_only
    nlohmann_json::nlohmann_json
)

target_compile_features(wingman_androidagent PUBLIC cxx_std_23)
