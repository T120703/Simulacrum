cmake_minimum_required(VERSION 3.16)
project(simulacrum_nexus LANGUAGES CXX)

include(CTest)
option(NEXUS_BUILD_TESTS "Build nexus unit tests" ON)

add_subdirectory(submodules/primitives/clock-core)
add_subdirectory(submodules/primitives/io-protocol)
add_subdirectory(submodules/primitives/transport-core)
add_subdirectory(submodules/primitives/mcp-bridge)
add_subdirectory(submodules/orchestration/nexus-runtime)

# Umbrella facade target (grows as Phase 1-4 submodules are added)
add_library(nexus-facade INTERFACE)
add_library(Simulacrum::Nexus ALIAS nexus-facade)

target_include_directories(nexus-facade
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(nexus-facade
    INTERFACE
        Simulacrum::NexusClock
        Simulacrum::NexusProtocol
        Simulacrum::NexusTransport
        Simulacrum::NexusMcp
        Simulacrum::NexusCore
)

target_compile_features(nexus-facade INTERFACE cxx_std_17)

if(NEXUS_BUILD_TESTS)
    add_executable(nexus-facade-tests
        tests/test_nexus_facade.cpp
    )
    target_link_libraries(nexus-facade-tests PRIVATE Simulacrum::Nexus)
    target_compile_features(nexus-facade-tests PRIVATE cxx_std_17)
    set_target_properties(nexus-facade-tests PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    target_compile_options(nexus-facade-tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME nexus_facade_tests COMMAND nexus-facade-tests)
endif()
