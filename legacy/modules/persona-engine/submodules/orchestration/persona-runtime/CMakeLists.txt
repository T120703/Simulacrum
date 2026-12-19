cmake_minimum_required(VERSION 3.16)

set(PERSONA_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(PERSONA_STANDALONE ON)
    project(SimulacrumPersona LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

get_filename_component(PERSONA_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../ ABSOLUTE)

if(PERSONA_STANDALONE)
    set(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX OFF CACHE BOOL "Disable sherpa-onnx" FORCE)
endif()

if(NOT TARGET SQLite::SQLite3)
    if(EXISTS "${PERSONA_ROOT_DIR}/third-party/sqlite-amalgamation/sqlite3.c")
        add_library(persona-sqlite3-static STATIC
            ${PERSONA_ROOT_DIR}/third-party/sqlite-amalgamation/sqlite3.c)
        target_include_directories(persona-sqlite3-static PUBLIC
            ${PERSONA_ROOT_DIR}/third-party/sqlite-amalgamation)
        add_library(SQLite::SQLite3 ALIAS persona-sqlite3-static)
    else()
        find_package(SQLite3 REQUIRED)
    endif()
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
    if(NOT nlohmann_json_FOUND)
        include(FetchContent)
        FetchContent_Declare(nlohmann_json
            URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
endif()

if(NOT TARGET intent-recognizer)
    set(INTENT_RECOGNIZER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(INTENT_RECOGNIZER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(${PERSONA_ROOT_DIR}/legacy/modules/intent-engine/submodules/primitives/intent-recognizer
                     ${CMAKE_BINARY_DIR}/intent-recognizer)
endif()

if(NOT TARGET emotion-model)
    set(EMOTION_MODEL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../primitives/emotion-model
                     ${CMAKE_BINARY_DIR}/emotion-model)
endif()

add_library(persona STATIC
    src/persona_store.cpp
    src/persona_trigger_matcher.cpp
    src/external_feedback_analyzer.cpp
    src/greeting_manager.cpp
    src/persona_engine.cpp
    src/persona_prompt_formatter.cpp
)

add_library(Simulacrum::Persona ALIAS persona)

target_include_directories(persona
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(persona
    PUBLIC
        Simulacrum::EmotionModel
        Simulacrum::IntentRecognizer
        nlohmann_json::nlohmann_json
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(persona PUBLIC cxx_std_17)
set_target_properties(persona PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(persona PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(PERSONA_BUILD_TESTS "Build persona module unit tests" ON)
if(PERSONA_BUILD_TESTS)
    enable_testing()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persona_stage1.cpp)
        add_executable(persona_stage1_tests tests/test_persona_stage1.cpp)
        target_link_libraries(persona_stage1_tests PRIVATE Simulacrum::Persona SQLite::SQLite3)
        target_compile_features(persona_stage1_tests PRIVATE cxx_std_17)
        add_test(NAME persona_stage1_tests COMMAND persona_stage1_tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persona_stage2.cpp)
        add_executable(persona_stage2_tests tests/test_persona_stage2.cpp)
        target_link_libraries(persona_stage2_tests PRIVATE Simulacrum::Persona SQLite::SQLite3)
        target_compile_features(persona_stage2_tests PRIVATE cxx_std_17)
        add_test(NAME persona_stage2_tests COMMAND persona_stage2_tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persona_engine.cpp)
        add_executable(persona_engine_tests tests/test_persona_engine.cpp)
        target_link_libraries(persona_engine_tests PRIVATE Simulacrum::Persona SQLite::SQLite3)
        target_compile_features(persona_engine_tests PRIVATE cxx_std_17)
        add_test(NAME persona_engine_tests COMMAND persona_engine_tests)
    endif()
endif()