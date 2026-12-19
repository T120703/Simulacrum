cmake_minimum_required(VERSION 3.16)
project(nexus_clock_core LANGUAGES CXX)

find_package(Threads REQUIRED)
include(CTest)

add_library(nexus-clock-core STATIC
    src/clock.cpp
    src/timer_scheduler.cpp
)
add_library(Simulacrum::NexusClock ALIAS nexus-clock-core)

target_include_directories(nexus-clock-core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(nexus-clock-core
    PUBLIC
        Threads::Threads
)

target_compile_features(nexus-clock-core PUBLIC cxx_std_17)
set_target_properties(nexus-clock-core PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
)

target_compile_options(nexus-clock-core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(NEXUS_BUILD_TESTS)
    add_executable(nexus-clock-core-tests
        tests/test_clock_core.cpp
    )
    target_link_libraries(nexus-clock-core-tests
        PRIVATE
            Simulacrum::NexusClock
    )
    target_compile_features(nexus-clock-core-tests PRIVATE cxx_std_17)
    set_target_properties(nexus-clock-core-tests PROPERTIES
        CXX_STANDARD          17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS        OFF
    )
    target_compile_options(nexus-clock-core-tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME nexus_clock_core_tests COMMAND nexus-clock-core-tests)
endif()
