cmake_minimum_required(VERSION 3.20)

# Wingman performance benchmarks

project(wingman_benchmarks LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Benchmark executables
add_executable(kvstore_bench
    kvstore_bench.cpp
)

target_include_directories(kvstore_bench PRIVATE
    ${CMAKE_SOURCE_DIR}/lib/wingman/include
)

target_link_libraries(kvstore_bench PRIVATE
    wingman
)

# EventHub throughput (synchronous dispatch is the common path of the event surface)
add_executable(event_hub_bench
    event_hub_bench.cpp
)
target_include_directories(event_hub_bench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/lib/wingman/include
)
target_link_libraries(event_hub_bench PRIVATE
    wingman
)

# PatternMatcher matching core (findImage implementation on the Android/trigger
# path; fully synthetic frames, no display dependency; sizes aligned with
# vision_bench for side-by-side readings)
add_executable(matcher_bench
    matcher_bench.cpp
)
target_include_directories(matcher_bench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/lib/wingman/include
)
target_link_libraries(matcher_bench PRIVATE
    wingman
)

# Lua engine and module glue round-trip (requires wingman::lua to self-register the engine)
if(TARGET wingman::lua)
    add_executable(lua_bench
        lua_bench.cpp
    )
    target_include_directories(lua_bench PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/lib/wingman/include
        ${CMAKE_SOURCE_DIR}/libs/lua/include
    )
    target_link_libraries(lua_bench PRIVATE
        wingman
        wingman::lua
    )
endif()

# Vision pipeline (screenshot / find-color / find-image) is compiled only in the
# OpenCV profile; it skips itself at runtime when no display is available
if(WINGMAN_HAS_OPENCV)
    add_executable(vision_bench
        vision_bench.cpp
    )
    target_include_directories(vision_bench PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/lib/wingman/include
    )
    target_link_libraries(vision_bench PRIVATE
        wingman
    )
endif()

# Windows-specific
if(WIN32)
    target_link_libraries(kvstore_bench PRIVATE
        ws2_32
    )
    target_link_libraries(event_hub_bench PRIVATE
        ws2_32
    )
    if(TARGET lua_bench)
        target_link_libraries(lua_bench PRIVATE
            ws2_32
        )
    endif()
    if(TARGET vision_bench)
        target_link_libraries(vision_bench PRIVATE
            ws2_32
        )
    endif()
endif()
