cmake_minimum_required(VERSION 3.20)

# ========== wingman ==========
# Core functionality module - I/O, screen, window, triggers, etc.

if(APPLE)
    project(wingman LANGUAGES CXX OBJCXX)
else()
    project(wingman LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# strict mode (linux/unix macro guards, see src/platform/linux/strict_std.hpp)
set(CMAKE_CXX_EXTENSIONS OFF)

# Find dependencies
find_package(OpenCV CONFIG QUIET)
if(OpenCV_FOUND)
    # vcpkg allowlist: manifest install (.../vcpkg_installed/...) or classic toolchain install
    # (${_VCPKG_INSTALLED_DIR}=<vcpkg-root>/installed). All other sources (/usr/local,
    # Homebrew, system SDKs, etc.) are rejected -- CLAUDE.md dependency rules 2/3.
    if(NOT OpenCV_DIR MATCHES "/vcpkg_installed/" AND
       NOT (_VCPKG_INSTALLED_DIR AND OpenCV_DIR MATCHES "^${_VCPKG_INSTALLED_DIR}/"))
        message(STATUS "Ignoring non-vcpkg OpenCV at ${OpenCV_DIR}")
        set(OpenCV_FOUND FALSE)
    endif()
endif()
# Propagate OpenCV availability to sibling subdirectories (e.g., tests)
set(WINGMAN_HAS_OPENCV ${OpenCV_FOUND} CACHE INTERNAL "OpenCV available for wingman")
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(CURL QUIET)
# tests/ is added by a parallel add_subdirectory from the root CMakeLists (not a subtree
# of this directory), so the imported target (CURL::libcurl) is not visible in its scope;
# pass it through a CACHE INTERNAL variable (update_test's file:// e2e section is compiled
# under the same condition as the library-side WINGMAN_HAS_CURL).
set(WINGMAN_HAS_CURL ${CURL_FOUND} CACHE INTERNAL "CURL available for wingman")
find_package(OpenSSL QUIET)
find_package(unofficial-sqlite3 CONFIG)
if(WINGMAN_BUILD_LUA)
    find_package(unofficial-lua CONFIG)
endif()

# ========== Source Files ==========
set(WINGMAN_SOURCES
    # Core architecture
    src/core/component.cpp
    src/core/event_bus.cpp
    src/event.cpp

    # Vision and capture
    src/bitmap.cpp
    src/vision/image_analyzer.cpp

    # I/O
    src/platform/screen_image_codec.cpp
    src/platform/screen_backend.cpp
    src/platform/window_backend.cpp
    src/ui_automation.cpp
    src/clipboard.cpp
    src/filewatcher.cpp

    # Triggers
    src/trigger_engine.cpp
    src/hotkey.cpp
    src/system_watcher.cpp

    # System modules (note: performance.cpp needs OpenCV, added later)
    src/security.cpp
    src/crypt.cpp

    # Storage
    src/storage.cpp

    # Configuration and utilities
    src/config.cpp
    src/json.cpp
    src/kvstore.cpp

    # IPC communication
    src/platform/ipc_factory.cpp
    src/platform/common/tcp_channel.cpp
    src/platform/posix/unix_socket_channel.cpp

    # App data dir / platform name (path base for self-describing metadata like crash capture)
    src/platform/app_paths.cpp

    # Network
    src/http.cpp
    src/update.cpp
    src/update_poller.cpp
    src/node_status.cpp

    # TOTP utilities
    src/verification.cpp
    src/behavior_tree.cpp
    src/game_profile.cpp
    src/human.cpp
    src/smart_trigger.cpp

    # Macro recording: platform-independent state machine/export/playback (capture lives in src/platform/*/)
    src/recorder.cpp

    # Script abstraction layer (language-agnostic module descriptors)
    src/script_manager.cpp
    src/script/modules/screen_module.cpp
    src/script/modules/input_module.cpp
    src/script/modules/window_module.cpp
    src/script/modules/process_module.cpp
    src/script/modules/util_module.cpp
    src/script/modules/system_module.cpp
    src/script/modules/security_module.cpp
    src/script/modules/crypto_module.cpp
    src/script/modules/performance_module.cpp
    src/script/modules/game_profile_module.cpp
    src/script/modules/vision_module.cpp
    src/script/modules/misc_modules.cpp
    src/script/modules/config_module.cpp
    src/script/modules/verification_module.cpp
    src/script/modules/human_module.cpp
    src/script/modules/debugger_module.cpp
    src/script/modules/http_module.cpp
    src/script/modules/transport_module.cpp
    src/script/modules/json_module.cpp
    src/script/modules/kv_module.cpp
    src/script/modules/db_connection.cpp
    src/script/modules/db_module.cpp
    src/script/modules/ini_module.cpp
    src/script/modules/event_module.cpp
    src/script/modules/inbox_module.cpp
    src/script/modules/team_module.cpp
    src/script/modules/fsm_module.cpp
    src/script/modules/task_module.cpp
    src/script/modules/notify_module.cpp
    src/script/modules/orchestration_module.cpp
    src/script/modules/clipboard_module.cpp
    src/script/modules/filewatcher_module.cpp
    src/script/modules/file_module.cpp
    src/script/modules/hotkey_module.cpp
    src/script/modules/systemwatch_module.cpp
    src/script/modules/macro_module.cpp
    src/script/modules/script_module.cpp
    src/script/modules/ml_module.cpp
    src/script/modules/timer_module.cpp
    src/script/modules/module_registry.cpp
    src/platform/input_factory.cpp
    src/platform/mock/mock_input.cpp

    # Transport-agnostic command dispatcher and handlers
    src/rpc/rpc_dispatcher.cpp
    src/rpc/handlers/trigger_handler.cpp
    src/rpc/handlers/asset_handler.cpp
)

# OCR support (optional)
if(DEFINED WINGMAN_ENABLE_OCR AND WINGMAN_ENABLE_OCR)
    list(APPEND WINGMAN_SOURCES src/ocr.cpp)
    add_compile_definitions(WINGMAN_ENABLE_OCR)
else()
    # Use stub implementation
    list(APPEND WINGMAN_SOURCES src/ocr_stub.cpp)
endif()

# ML support (optional)
# Detection post-processing pure functions (decodeYoloOutput/nmsBoxes, zero onnxruntime deps):
# ML and stub builds pick one of two implementations; this file compiles under both so
# the post-processing logic has a single testable source.
list(APPEND WINGMAN_SOURCES src/ml_postprocess.cpp)
if(DEFINED WINGMAN_ENABLE_ML AND WINGMAN_ENABLE_ML)
    # Missing dependency is a hard error, never a silent stub fallback (vcpkg manifest needs the ml feature)
    find_package(onnxruntime CONFIG REQUIRED)
    list(APPEND WINGMAN_SOURCES src/ml.cpp)
    add_compile_definitions(WINGMAN_ENABLE_ML)
else()
    # Use stub implementation
    list(APPEND WINGMAN_SOURCES src/ml_stub.cpp)
endif()

# Vision support (optional, requires vcpkg OpenCV)
if(OpenCV_FOUND AND TARGET opencv_core)
    list(APPEND WINGMAN_SOURCES
        src/vision.cpp
        src/vision_ai.cpp
        src/performance.cpp
    )
    add_compile_definitions(WINGMAN_ENABLE_VISION)
    message(STATUS "Vision support enabled (vcpkg OpenCV found)")
else()
    # Use stub implementation
    list(APPEND WINGMAN_SOURCES src/vision_stub.cpp)
    message(STATUS "Vision support disabled (vcpkg OpenCV not found)")
endif()

# ========== Platform-Specific Source Files ==========
if(WIN32)
    list(APPEND WINGMAN_SOURCES
        src/platform/win/capture_source.cpp
        src/platform/win/screenshot_reporter.cpp
        src/platform/win/msvc_link_pragmas.cpp
        src/platform/win/clipboard_factory.cpp
        src/platform/win/win32_clipboard.cpp
        src/platform/win/win32_filewatcher.cpp
        src/platform/win/filewatcher_factory.cpp
        src/platform/win/named_pipe_channel.cpp
        src/platform/win/gdi_capture.cpp
        src/platform/win/sendinput_input.cpp
        src/platform/win/win32_window.cpp
        src/platform/win/win32_screen.cpp
        src/platform/win/win_automation.cpp
        src/platform/win/win32_process.cpp
        src/platform/win/win32_system.cpp
        src/platform/win/win32_recorder.cpp
        src/platform/win/win32_trigger.cpp
        src/platform/win/script_helpers.cpp
        src/platform/win/security_helpers.cpp
    )
elseif(APPLE)
    list(APPEND WINGMAN_SOURCES
        src/platform/mac/cgevent_input.cpp
        src/platform/mac/cocoa_window.cpp
        src/platform/mac/cocoa_screen.cpp
        src/platform/mac/mac_automation.cpp
        src/platform/mac/posix_process.cpp
        src/platform/mac/darwin_system.cpp
        src/platform/mac/cocoa_recorder.cpp
        src/platform/mac/sccapture_capture.cpp
        src/platform/mac/cocoa_clipboard.cpp
        src/platform/mac/clipboard_factory.cpp
        src/platform/mac/fsevents_filewatcher.cpp
        src/platform/mac/filewatcher_factory.cpp
        src/platform/posix/script_helpers.cpp
        src/platform/posix/security_helpers.cpp
        src/platform/posix/posix_trigger.cpp
    )
    set_source_files_properties(
        src/platform/mac/cgevent_input.cpp
        src/platform/mac/cocoa_window.cpp
        src/platform/mac/cocoa_screen.cpp
        src/platform/mac/mac_automation.cpp
        src/platform/mac/cocoa_recorder.cpp
        src/platform/mac/sccapture_capture.cpp
        src/platform/mac/cocoa_clipboard.cpp
        src/platform/mac/fsevents_filewatcher.cpp
        PROPERTIES LANGUAGE OBJCXX
    )
    # macOS requires Cocoa framework
    find_library(FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
    find_library(COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
    find_library(SCREENCAPTUREKIT_FRAMEWORK ScreenCaptureKit)
elseif(ANDROID)
    # Android tenant (A2, docs/android-agent-design.md section 5.6 reverse JNI bridge):
    # host bridge abstraction + MediaProjection capture source. lib/wingman proper still does not
    # build wholesale under the NDK (apps/android/cpp/CMakeLists.txt cherry-picks the vision/bitmap/tenant
    # subset to avoid this directory's heavyweight deps such as find_package(OpenSSL REQUIRED)).
    list(APPEND WINGMAN_SOURCES
        src/platform/android/android_host_bridge.cpp
        src/platform/android/android_capture.cpp
    )
elseif(UNIX AND NOT APPLE)
    list(APPEND WINGMAN_SOURCES
        src/platform/linux/x11_factory.cpp
        src/platform/linux/posix_process.cpp
        src/platform/linux/posix_system.cpp
        src/platform/linux/x11_recorder.cpp
        src/platform/linux/clipboard_factory.cpp
        src/platform/linux/filewatcher_factory.cpp
        src/platform/linux/linux_ui_automation_factory.cpp
        src/platform/posix/posix_trigger.cpp
        src/platform/posix/script_helpers.cpp
        src/platform/posix/security_helpers.cpp
    )
    # Linux requires X11 and XRandR
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(X11 REQUIRED x11)
    pkg_check_modules(XRANDR REQUIRED xrandr)
    pkg_check_modules(XEXT REQUIRED xext)
    pkg_check_modules(XTST REQUIRED xtst)
endif()

# ========== MCP stdio server (cross-platform, always compiled) ==========
# Protocol layer and 7 tools for the `wingman-agent mcp` subcommand (platform differences
# branch inside mcp_tools: screen_shot goes through the vision build gate above; the UIA production
# path degrades gracefully at runtime).
list(APPEND WINGMAN_SOURCES
    src/mcp/mcp_server.cpp
    src/mcp/mcp_tools.cpp
)

# ========== Create Library ==========
find_package(Threads REQUIRED)
add_library(wingman STATIC ${WINGMAN_SOURCES})
target_link_libraries(wingman PRIVATE Threads::Threads)
if(DEFINED WINGMAN_ENABLE_ML AND WINGMAN_ENABLE_ML)
    # The session library propagates PRIVATE as LINK_ONLY to consumers' link step (static lib semantics),
    # keeping onnxruntime headers visible only inside the library
    target_link_libraries(wingman PRIVATE onnxruntime::onnxruntime)
endif()

# Debug info
message(STATUS "WINGMAN_GENERATED_DIR in wingman: ${WINGMAN_GENERATED_DIR}")

# Include directories
target_include_directories(wingman PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
# Add generated header file directory (without generator expression)
target_include_directories(wingman PUBLIC ${WINGMAN_GENERATED_DIR})

# Platform-private headers live inside src/platform/<os>/ (thin-layer discipline,
# docs/platform-abstraction-design.md §8): visible to the wingman target only.
target_include_directories(wingman PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Link libraries
set(WINGMAN_LINK_LIBS
    nlohmann_json::nlohmann_json
)

# Add OpenCV (if available)
if(OpenCV_FOUND AND TARGET opencv_core)
    list(APPEND WINGMAN_LINK_LIBS opencv_core opencv_imgproc opencv_imgcodecs)
endif()

# Add CURL (if available)
if(TARGET CURL::libcurl)
    list(APPEND WINGMAN_LINK_LIBS CURL::libcurl)
    target_compile_definitions(wingman PRIVATE WINGMAN_HAS_CURL)
    message(STATUS "HTTP support enabled (CURL found)")
else()
    message(STATUS "HTTP support disabled (CURL not found)")
endif()

if(TARGET OpenSSL::Crypto)
    list(APPEND WINGMAN_LINK_LIBS OpenSSL::Crypto)
endif()

# Add sqlite3 (if available)
if(TARGET unofficial::sqlite3::sqlite3)
    list(APPEND WINGMAN_LINK_LIBS unofficial::sqlite3::sqlite3)
    target_compile_definitions(wingman PUBLIC WINGMAN_HAS_SQLITE)
endif()

# Add Lua (if available)
if(WINGMAN_BUILD_LUA AND TARGET unofficial::lua::lua)
    list(APPEND WINGMAN_LINK_LIBS unofficial::lua::lua)
    target_compile_definitions(wingman PUBLIC WINGMAN_HAS_LUA)
endif()

target_link_libraries(wingman PUBLIC ${WINGMAN_LINK_LIBS})

# macOS-specific frameworks
if(APPLE)
    target_link_libraries(wingman PUBLIC
        "-framework Foundation"
        "-framework Cocoa"
        "-framework CoreGraphics"
        "-framework ImageIO"
    )
    if(SCREENCAPTUREKIT_FRAMEWORK)
        target_link_libraries(wingman PUBLIC "-framework ScreenCaptureKit")
        target_compile_definitions(wingman PUBLIC HAVE_SCREENCAPTUREKIT)
    endif()
endif()
# spdlog uses header-only, no transitive link dependencies
target_link_libraries(wingman PRIVATE spdlog::spdlog_header_only)

# OpenSSL for AES-256-GCM encryption
find_package(OpenSSL REQUIRED)
target_link_libraries(wingman PRIVATE OpenSSL::SSL OpenSSL::Crypto)

# hiredis for Redis client (remote events)
find_package(hiredis CONFIG QUIET)
if(hiredis_FOUND)
    target_link_libraries(wingman PUBLIC hiredis::hiredis)
    target_compile_definitions(wingman PUBLIC WINGMAN_HAS_HIREDIS)
    message(STATUS "Wingman: remote events enabled (hiredis)")
else()
    message(STATUS "Wingman: remote events disabled (hiredis not found)")
endif()

# Transport library for networking (TCP/UDP)
if(TARGET wingman::transport)
    target_link_libraries(wingman PUBLIC wingman::transport)
    target_compile_definitions(wingman PUBLIC WINGMAN_HAS_TRANSPORT)
    message(STATUS "Wingman: linking wingman::transport")
endif()

# Windows-specific libraries
if(WIN32)
    target_link_libraries(wingman PUBLIC
        gdiplus
        user32
        gdi32
        comdlg32
        ws2_32
    )
    target_compile_definitions(wingman PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

# Linux-specific libraries
if(UNIX AND NOT APPLE)
    target_include_directories(wingman PRIVATE ${X11_INCLUDE_DIRS} ${XRANDR_INCLUDE_DIRS} ${XEXT_INCLUDE_DIRS} ${XTST_INCLUDE_DIRS})
    target_link_libraries(wingman PUBLIC ${X11_LIBRARIES} ${XRANDR_LIBRARIES} ${XEXT_LIBRARIES} ${XTST_LIBRARIES})
    target_compile_definitions(wingman PUBLIC LINUX_PLATFORM)
endif()

# Export library
add_library(wingman::wingman ALIAS wingman)

# ========== Compile Options ==========
target_compile_features(wingman PUBLIC cxx_std_23)

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(wingman PRIVATE /W4 /utf-8)
else()
    target_compile_options(wingman PRIVATE -Wall -Wextra -Wpedantic)
endif()
