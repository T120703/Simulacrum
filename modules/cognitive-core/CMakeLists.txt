cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveCore LANGUAGES CXX)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json REQUIRED)
endif()

set(COGNITIVE_CORE_SOURCES
    src/agent_registry.cpp
    src/goal_planner.cpp
    src/cognitive_store.cpp
    src/difficulty_estimator.cpp
    src/decision_policy.cpp
)

# File tahap C2 akan otomatis ikut dikompilasi begitu ditambahkan
foreach(_opt_src
    src/tool_registry.cpp
    src/worker_action_parser.cpp
    src/cognitive_core.cpp)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${_opt_src})
        list(APPEND COGNITIVE_CORE_SOURCES ${_opt_src})
    endif()
endforeach()

add_library(cognitive-core STATIC ${COGNITIVE_CORE_SOURCES})
add_library(Simulacrum::CognitiveCore ALIAS cognitive-core)

target_include_directories(cognitive-core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(cognitive-core
    PUBLIC
        nlohmann_json::nlohmann_json
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(cognitive-core PUBLIC cxx_std_17)
set_target_properties(cognitive-core PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
)

target_compile_options(cognitive-core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(COGNITIVE_CORE_BUILD_TESTS "Build cognitive-core unit tests" ON)
if(COGNITIVE_CORE_BUILD_TESTS)
    add_executable(cognitive_stage3_tests tests/test_cognitive_stage3.cpp)
    target_link_libraries(cognitive_stage3_tests PRIVATE Simulacrum::CognitiveCore)
    add_test(NAME cognitive_stage3_tests COMMAND cognitive_stage3_tests)
    enable_testing()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cognitive_stage1.cpp)
        add_executable(cognitive_stage1_tests tests/test_cognitive_stage1.cpp)
        target_link_libraries(cognitive_stage1_tests PRIVATE Simulacrum::CognitiveCore SQLite::SQLite3)
        target_compile_features(cognitive_stage1_tests PRIVATE cxx_std_17)
        add_test(NAME cognitive_stage1_tests COMMAND cognitive_stage1_tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cognitive_stage2.cpp)
        add_executable(cognitive_stage2_tests tests/test_cognitive_stage2.cpp)
        target_link_libraries(cognitive_stage2_tests PRIVATE Simulacrum::CognitiveCore SQLite::SQLite3)
        target_compile_features(cognitive_stage2_tests PRIVATE cxx_std_17)
        add_test(NAME cognitive_stage2_tests COMMAND cognitive_stage2_tests)
    endif()
endif()
