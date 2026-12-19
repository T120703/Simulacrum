cmake_minimum_required(VERSION 3.16)

set(INTENT_ENGINE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(INTENT_ENGINE_STANDALONE ON)
endif()

get_filename_component(INTENT_ENGINE_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../ ABSOLUTE)

if(INTENT_ENGINE_STANDALONE)
    project(intent-engine LANGUAGES CXX C)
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
        add_subdirectory(${INTENT_ENGINE_ROOT_DIR}/third-party/llama.cpp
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

if(NOT TARGET runtime-engine)
    set(RUNTIME_ENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${INTENT_ENGINE_ROOT_DIR}/legacy/modules/runtime-engine
                     ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

option(INTENT_ENGINE_ENABLE_PROMPT_INJECTOR "Aktifkan submodule prompt-injector" ON)
option(INTENT_ENGINE_ENABLE_ACTION_EXECUTOR "Aktifkan submodule action-executor" ON)
option(INTENT_ENGINE_ENABLE_PIPELINE "Aktifkan submodule intent-pipeline" ON)
option(INTENT_ENGINE_BUILD_TESTS "Build semua test intent-engine" ON)
option(INTENT_ENGINE_BUILD_EXAMPLES "Build contoh/demo intent-engine" ON)

set(_INTENT_ENGINE_BUILD_PIPELINE ${INTENT_ENGINE_ENABLE_PIPELINE})
if(_INTENT_ENGINE_BUILD_PIPELINE AND
   (NOT INTENT_ENGINE_ENABLE_PROMPT_INJECTOR OR NOT INTENT_ENGINE_ENABLE_ACTION_EXECUTOR))
    message(STATUS "[intent-engine] intent-pipeline dinonaktifkan karena membutuhkan prompt-injector dan action-executor")
    set(_INTENT_ENGINE_BUILD_PIPELINE OFF)
endif()

set(INTENT_RECOGNIZER_BUILD_TESTS ${INTENT_ENGINE_BUILD_TESTS} CACHE BOOL "" FORCE)
set(INTENT_RECOGNIZER_BUILD_EXAMPLES ${INTENT_ENGINE_BUILD_EXAMPLES} CACHE BOOL "" FORCE)
set(PROMPT_INJECTOR_BUILD_TESTS ${INTENT_ENGINE_BUILD_TESTS} CACHE BOOL "" FORCE)
set(ACTION_EXECUTOR_BUILD_TESTS ${INTENT_ENGINE_BUILD_TESTS} CACHE BOOL "" FORCE)
set(INTENT_PIPELINE_BUILD_TESTS ${INTENT_ENGINE_BUILD_TESTS} CACHE BOOL "" FORCE)
set(INTENT_PIPELINE_BUILD_EXAMPLES ${INTENT_ENGINE_BUILD_EXAMPLES} CACHE BOOL "" FORCE)

add_subdirectory(submodules/primitives/intent-recognizer)

if(INTENT_ENGINE_ENABLE_PROMPT_INJECTOR)
    add_subdirectory(submodules/primitives/prompt-injector)
endif()

if(INTENT_ENGINE_ENABLE_ACTION_EXECUTOR)
    add_subdirectory(submodules/primitives/action-executor)
endif()

if(_INTENT_ENGINE_BUILD_PIPELINE)
    add_subdirectory(submodules/orchestration/intent-pipeline)
endif()

add_library(intent-engine INTERFACE)
add_library(Simulacrum::IntentEngine ALIAS intent-engine)

target_include_directories(intent-engine
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(intent-engine INTERFACE cxx_std_17)
target_link_libraries(intent-engine INTERFACE intent-recognizer)
target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_RECOGNIZER=1)

if(INTENT_ENGINE_ENABLE_PROMPT_INJECTOR)
    target_link_libraries(intent-engine INTERFACE prompt-injector)
    target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_PROMPT_INJECTOR=1)
else()
    target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_PROMPT_INJECTOR=0)
endif()

if(INTENT_ENGINE_ENABLE_ACTION_EXECUTOR)
    target_link_libraries(intent-engine INTERFACE action-executor)
    target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_ACTION_EXECUTOR=1)
else()
    target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_ACTION_EXECUTOR=0)
endif()

if(_INTENT_ENGINE_BUILD_PIPELINE)
    target_link_libraries(intent-engine INTERFACE intent-pipeline)
    target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_PIPELINE=1)
else()
    target_compile_definitions(intent-engine INTERFACE INTENT_ENGINE_HAS_PIPELINE=0)
endif()

if(INTENT_ENGINE_BUILD_TESTS)
    add_executable(intent-engine-facade-tests tests/test_facade.cpp)
    target_link_libraries(intent-engine-facade-tests PRIVATE Simulacrum::IntentEngine)
    target_compile_options(intent-engine-facade-tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME intent_engine_facade_tests COMMAND intent-engine-facade-tests)
endif()

message(STATUS "[intent-engine] Umbrella target configured (standalone=${INTENT_ENGINE_STANDALONE}, pipeline=${_INTENT_ENGINE_BUILD_PIPELINE})")
