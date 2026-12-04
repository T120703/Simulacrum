cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveAgentRegistry LANGUAGES CXX)

add_library(cognitive-agent-registry STATIC
    src/agent_registry.cpp
)
add_library(Simulacrum::Cognitive::AgentRegistry ALIAS cognitive-agent-registry)

target_include_directories(cognitive-agent-registry
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(cognitive-agent-registry
    PUBLIC
        Simulacrum::Cognitive::ToolRegistry
)

target_compile_features(cognitive-agent-registry PUBLIC cxx_std_17)
set_target_properties(cognitive-agent-registry PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(cognitive-agent-registry PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_build_agent_registry_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
else()
    option(COGNITIVE_AGENT_REGISTRY_BUILD_TESTS "Build agent-registry unit tests" ON)
    set(_build_agent_registry_tests ${COGNITIVE_AGENT_REGISTRY_BUILD_TESTS})
endif()

if(_build_agent_registry_tests)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        enable_testing()
    endif()
    add_executable(cognitive_agent_registry_tests tests/test_agent_registry.cpp)
    target_link_libraries(cognitive_agent_registry_tests PRIVATE Simulacrum::Cognitive::AgentRegistry)
    target_compile_features(cognitive_agent_registry_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_agent_registry_tests COMMAND cognitive_agent_registry_tests)
endif()
