# CMAKE_TOOLCHAIN_FILE entry point for AGP: vcpkg + NDK toolchain overlay.
#
# The vcpkg toolchain never automatically loads the NDK's android.toolchain.cmake
# (official triplets don't set VCPKG_CHAINLOAD_TOOLCHAIN_FILE either; callers must
# wire it up themselves, see the helper pattern on the vcpkg official docs Android
# page). Skipping that wiring means all NDK variables are lost, no sysroot is set,
# CMake produces no File API toolchains object, and AGP reports
# "sysroot has not been initialized" while parsing the reply.
#
# Order matters: VCPKG_CHAINLOAD_TOOLCHAIN_FILE must be set before including
# vcpkg.cmake (the latter directly includes the file this variable points to
# during its loading phase).

if(NOT DEFINED VCPKG_CHAINLOAD_TOOLCHAIN_FILE)
    # AGP passes the NDK via -DANDROID_NDK=<path>; fall back to env vars on the command line
    if(DEFINED ANDROID_NDK)
        set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${ANDROID_NDK}/build/cmake/android.toolchain.cmake")
    elseif(DEFINED ENV{ANDROID_NDK_HOME})
        set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "$ENV{ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake")
    else()
        message(FATAL_ERROR "vcpkg-android.cmake: requires ANDROID_NDK (passed automatically by AGP) or the ANDROID_NDK_HOME environment variable")
    endif()
endif()

if(NOT DEFINED WINGMAN_VCPKG_ROOT)
    if(DEFINED ENV{VCPKG_ROOT})
        set(WINGMAN_VCPKG_ROOT "$ENV{VCPKG_ROOT}")
    else()
        message(FATAL_ERROR "vcpkg-android.cmake: requires -DWINGMAN_VCPKG_ROOT=<vcpkg install root> (wingmanVcpkgRoot in gradle.properties) or the VCPKG_ROOT environment variable")
    endif()
endif()

# vcpkg.cmake only propagates its fixed variable list into try_compile; custom
# variables must be registered explicitly, otherwise WINGMAN_VCPKG_ROOT is lost
# when try_compile re-runs this file
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES WINGMAN_VCPKG_ROOT)

include("${WINGMAN_VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
