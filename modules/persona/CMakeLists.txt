cmake_minimum_required(VERSION 3.16)
project(SimulacrumPersona LANGUAGES CXX)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json REQUIRED)
endif()

add_library(persona STATIC
    src/plutchik_emotion_model.cpp
    src/null_emotion_model.cpp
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
        Simulacrum::IntentInjector
        nlohmann_json::nlohmann_json
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(persona PUBLIC cxx_std_17)
set_target_properties(persona PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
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