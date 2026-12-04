cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveDecisionPolicy LANGUAGES CXX)

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json REQUIRED)
endif()

add_library(cognitive-decision-policy STATIC src/decision_policy.cpp)
add_library(Simulacrum::Cognitive::DecisionPolicy ALIAS cognitive-decision-policy)

target_include_directories(cognitive-decision-policy PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(cognitive-decision-policy PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(cognitive-decision-policy PUBLIC cxx_std_17)
set_target_properties(cognitive-decision-policy PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_build_decision_policy_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
else()
    option(COGNITIVE_DECISION_POLICY_BUILD_TESTS "Build decision-policy unit tests" ON)
    set(_build_decision_policy_tests ${COGNITIVE_DECISION_POLICY_BUILD_TESTS})
endif()

if(_build_decision_policy_tests)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        enable_testing()
    endif()
    add_executable(cognitive_decision_policy_tests tests/test_decision_policy.cpp)
    target_link_libraries(cognitive_decision_policy_tests PRIVATE Simulacrum::Cognitive::DecisionPolicy)
    target_compile_features(cognitive_decision_policy_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_decision_policy_tests COMMAND cognitive_decision_policy_tests)
endif()
