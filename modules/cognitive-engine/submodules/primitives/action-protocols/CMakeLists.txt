cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveActionProtocols LANGUAGES CXX)

add_library(cognitive-action-protocols STATIC
    src/worker_action_parser.cpp
    src/goal_plan_parser.cpp
)
add_library(Simulacrum::Cognitive::ActionProtocols ALIAS cognitive-action-protocols)

target_include_directories(cognitive-action-protocols
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(cognitive-action-protocols PUBLIC cxx_std_17)
set_target_properties(cognitive-action-protocols PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(cognitive-action-protocols PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_build_action_protocols_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
else()
    option(COGNITIVE_ACTION_PROTOCOLS_BUILD_TESTS "Build action-protocols unit tests" ON)
    set(_build_action_protocols_tests ${COGNITIVE_ACTION_PROTOCOLS_BUILD_TESTS})
endif()

if(_build_action_protocols_tests)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        enable_testing()
    endif()
    add_executable(cognitive_action_protocols_tests tests/test_action_protocols.cpp)
    target_link_libraries(cognitive_action_protocols_tests PRIVATE Simulacrum::Cognitive::ActionProtocols)
    target_compile_features(cognitive_action_protocols_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_action_protocols_tests COMMAND cognitive_action_protocols_tests)
endif()
