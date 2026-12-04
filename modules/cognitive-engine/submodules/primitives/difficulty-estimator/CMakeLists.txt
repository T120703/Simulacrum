cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveDifficultyEstimator LANGUAGES CXX)

add_library(cognitive-difficulty-estimator STATIC src/difficulty_estimator.cpp)
add_library(Simulacrum::Cognitive::DifficultyEstimator ALIAS cognitive-difficulty-estimator)

target_include_directories(cognitive-difficulty-estimator PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(cognitive-difficulty-estimator PUBLIC cxx_std_17)
set_target_properties(cognitive-difficulty-estimator PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_build_difficulty_estimator_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
else()
    option(COGNITIVE_DIFFICULTY_ESTIMATOR_BUILD_TESTS "Build difficulty-estimator unit tests" ON)
    set(_build_difficulty_estimator_tests ${COGNITIVE_DIFFICULTY_ESTIMATOR_BUILD_TESTS})
endif()

if(_build_difficulty_estimator_tests)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        enable_testing()
    endif()
    add_executable(cognitive_difficulty_estimator_tests tests/test_difficulty_estimator.cpp)
    target_link_libraries(cognitive_difficulty_estimator_tests PRIVATE Simulacrum::Cognitive::DifficultyEstimator)
    target_compile_features(cognitive_difficulty_estimator_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_difficulty_estimator_tests COMMAND cognitive_difficulty_estimator_tests)
endif()
