cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveToolRegistry LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(cognitive-tool-registry STATIC
    src/tool_registry.cpp
)
add_library(Simulacrum::Cognitive::ToolRegistry ALIAS cognitive-tool-registry)

target_include_directories(cognitive-tool-registry
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(cognitive-tool-registry PUBLIC Threads::Threads)

target_compile_features(cognitive-tool-registry PUBLIC cxx_std_17)
set_target_properties(cognitive-tool-registry PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(cognitive-tool-registry PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_build_tool_registry_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
else()
    option(COGNITIVE_TOOL_REGISTRY_BUILD_TESTS "Build tool-registry unit tests" ON)
    set(_build_tool_registry_tests ${COGNITIVE_TOOL_REGISTRY_BUILD_TESTS})
endif()

if(_build_tool_registry_tests)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        enable_testing()
    endif()
    add_executable(cognitive_tool_registry_tests tests/test_tool_registry.cpp)
    target_link_libraries(cognitive_tool_registry_tests PRIVATE Simulacrum::Cognitive::ToolRegistry)
    target_compile_features(cognitive_tool_registry_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_tool_registry_tests COMMAND cognitive_tool_registry_tests)
endif()
