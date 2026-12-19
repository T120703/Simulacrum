cmake_minimum_required(VERSION 3.16)
project(nexus_mcp_bridge LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(nexus-mcp-bridge STATIC
    src/mcp_client_bridge.cpp
    src/mcp_server_bridge.cpp
)
add_library(Simulacrum::NexusMcp ALIAS nexus-mcp-bridge)

target_include_directories(nexus-mcp-bridge
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(nexus-mcp-bridge
    PUBLIC Simulacrum::NexusTransport Threads::Threads
)
target_compile_features(nexus-mcp-bridge PUBLIC cxx_std_17)
set_target_properties(nexus-mcp-bridge PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_compile_options(nexus-mcp-bridge PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(NEXUS_BUILD_TESTS)
    add_executable(nexus_mcp_bridge_tests tests/test_mcp_bridge.cpp)
    target_link_libraries(nexus_mcp_bridge_tests PRIVATE Simulacrum::NexusMcp)
    target_compile_features(nexus_mcp_bridge_tests PRIVATE cxx_std_17)
    set_target_properties(nexus_mcp_bridge_tests PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    target_compile_options(nexus_mcp_bridge_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME nexus_mcp_bridge_tests COMMAND nexus_mcp_bridge_tests)
endif()
