# Crashpad build integration (crashpad-cmake wrapper; pinned submodules supply sources directly).
#
# Skips the wrapper repo's root-CMakeLists FetchContent path (its GIT_REPOSITORY
# would touch the network at configure time, and the single-argument
# FetchContent_Populate is deprecated in CMake 4.x). Instead, sets the
# *_git_SOURCE_DIR variables its module files depend on and then includes the
# module layer, matching the include order of the wrapper repo's root file.
# Submodule pins live in .gitmodules; upgrades go through submodule pointer updates.

find_package(ZLIB 1.2.8 REQUIRED)  # provided by the vcpkg manifest
find_package(Threads REQUIRED)

# The .S sources on non-MSVC platforms (Linux ELF note / mac capture context)
# need the ASM language; without it CMake silently skips .S files as headers
# and the link stage blows up with undefined references.
if(NOT MSVC)
    enable_language(ASM)
endif()

# The wrapper repo's root file fills in frameworks on APPLE; other platforms keep an empty interface target.
add_library(AppleFrameworks INTERFACE)

set(mini_chromium_git_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mini_chromium")
set(crashpad_git_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/crashpad")
set(lss_git_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lss")

# Copy the lss header into the crashpad tree (equivalent to the upstream gn build's dependency copy step).
file(COPY "${lss_git_SOURCE_DIR}/linux_syscall_support.h"
     DESTINATION "${crashpad_git_SOURCE_DIR}/third_party/lss")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/crashpad-cmake/cmake")

include(crashpad-common)
include(minichromium)
include(crashpad-compat)
include(crashpad-tools)
include(crashpad-util)
include(crashpad-client)
include(crashpad-minidump)
include(crashpad-snapshot)
include(crashpad-handler)

# The pinned sources are frozen at 2021; two exemptions for newer toolchains
# (verified required with GCC 15):
# 1) -Werror would turn new warnings from newer compilers into hard errors;
#    third-party code warnings are not a build gate for this repo.
# 2) GCC 13+ no longer transitively includes <cstdint>, and the pinned
#    chromium-lineage code widely lacks that include
#    (CXX only: passing -include cstdint to .S assembly compilation fails
#    because there is no C++ header search path).
if(NOT MSVC)
    target_compile_options(crashpad_common INTERFACE
        -Wno-error
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdint>"
    )
endif()
