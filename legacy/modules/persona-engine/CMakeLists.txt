cmake_minimum_required(VERSION 3.16)

set(PERSONA_ENGINE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(PERSONA_ENGINE_STANDALONE ON)
endif()

get_filename_component(PERSONA_ENGINE_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../ ABSOLUTE)

if(PERSONA_ENGINE_STANDALONE)
    project(persona-engine LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    set(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX OFF CACHE BOOL "Disable sherpa-onnx" FORCE)

    if(NOT TARGET llama)
        set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_COMMON ON CACHE BOOL "" FORCE)
        add_subdirectory(${PERSONA_ENGINE_ROOT_DIR}/third-party/llama.cpp
                         ${CMAKE_BINARY_DIR}/llama.cpp)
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

option(PERSONA_ENGINE_ENABLE_PERSONA "Aktifkan submodule persona" ON)
option(PERSONA_ENGINE_BUILD_TESTS "Build semua test persona-engine" ON)

if(PERSONA_ENGINE_ENABLE_PERSONA)
    if(NOT TARGET SQLite::SQLite3)
        if(EXISTS "${PERSONA_ENGINE_ROOT_DIR}/third-party/sqlite-amalgamation/sqlite3.c")
            add_library(persona-engine-sqlite3-static STATIC
                ${PERSONA_ENGINE_ROOT_DIR}/third-party/sqlite-amalgamation/sqlite3.c)
            target_include_directories(persona-engine-sqlite3-static PUBLIC
                ${PERSONA_ENGINE_ROOT_DIR}/third-party/sqlite-amalgamation)
            add_library(SQLite::SQLite3 ALIAS persona-engine-sqlite3-static)
        else()
            find_package(SQLite3 REQUIRED)
        endif()
    endif()

    if(NOT TARGET runtime-engine)
        set(RUNTIME_ENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory(${PERSONA_ENGINE_ROOT_DIR}/legacy/modules/runtime-engine
                         ${CMAKE_BINARY_DIR}/runtime-engine)
    endif()

    if(NOT TARGET intent-recognizer)
        set(INTENT_RECOGNIZER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(INTENT_RECOGNIZER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        add_subdirectory(${PERSONA_ENGINE_ROOT_DIR}/legacy/modules/intent-engine/submodules/primitives/intent-recognizer
                         ${CMAKE_BINARY_DIR}/intent-recognizer)
    endif()
endif()

set(EMOTION_MODEL_BUILD_TESTS ${PERSONA_ENGINE_BUILD_TESTS} CACHE BOOL "" FORCE)
set(PERSONA_BUILD_TESTS ${PERSONA_ENGINE_BUILD_TESTS} CACHE BOOL "" FORCE)

add_subdirectory(submodules/primitives/emotion-model)

if(PERSONA_ENGINE_ENABLE_PERSONA)
    add_subdirectory(submodules/orchestration/persona-runtime)
endif()

add_library(persona-engine INTERFACE)
add_library(Simulacrum::PersonaEngine ALIAS persona-engine)

target_include_directories(persona-engine
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(persona-engine INTERFACE cxx_std_17)
target_link_libraries(persona-engine INTERFACE emotion-model)
target_compile_definitions(persona-engine INTERFACE PERSONA_ENGINE_HAS_EMOTION_MODEL=1)

if(PERSONA_ENGINE_ENABLE_PERSONA)
    target_link_libraries(persona-engine INTERFACE persona)
    target_compile_definitions(persona-engine INTERFACE PERSONA_ENGINE_HAS_PERSONA=1)
else()
    target_compile_definitions(persona-engine INTERFACE PERSONA_ENGINE_HAS_PERSONA=0)
endif()

if(PERSONA_ENGINE_BUILD_TESTS)
    add_executable(persona-engine-facade-tests tests/test_facade.cpp)
    target_link_libraries(persona-engine-facade-tests PRIVATE Simulacrum::PersonaEngine)
    target_compile_options(persona-engine-facade-tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME persona_engine_facade_tests COMMAND persona-engine-facade-tests)
endif()

message(STATUS "[persona-engine] Umbrella target configured (standalone=${PERSONA_ENGINE_STANDALONE}, persona=${PERSONA_ENGINE_ENABLE_PERSONA})")
