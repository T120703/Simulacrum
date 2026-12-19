cmake_minimum_required(VERSION 3.16)

set(INTENT_PIPELINE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(INTENT_PIPELINE_STANDALONE ON)
endif()

get_filename_component(INTENT_PIPELINE_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../ ABSOLUTE)

if(INTENT_PIPELINE_STANDALONE)
    project(intent-pipeline LANGUAGES CXX C)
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
        add_subdirectory(${INTENT_PIPELINE_ROOT_DIR}/third-party/llama.cpp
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
    add_subdirectory(${INTENT_PIPELINE_ROOT_DIR}/legacy/modules/runtime-engine
                     ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

if(NOT TARGET intent-recognizer)
    set(INTENT_RECOGNIZER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(INTENT_RECOGNIZER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../primitives/intent-recognizer
                     ${CMAKE_BINARY_DIR}/intent-recognizer)
endif()

if(NOT TARGET prompt-injector)
    set(PROMPT_INJECTOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../primitives/prompt-injector
                     ${CMAKE_BINARY_DIR}/prompt-injector)
endif()

if(NOT TARGET action-executor)
    set(ACTION_EXECUTOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../primitives/action-executor
                     ${CMAKE_BINARY_DIR}/action-executor)
endif()

file(GLOB_RECURSE INTENT_PIPELINE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE INTENT_PIPELINE_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp)

if(NOT INTENT_PIPELINE_SOURCES)
    message(FATAL_ERROR "[intent-pipeline] Tidak ada .cpp di src/")
endif()

add_library(intent-pipeline STATIC
    ${INTENT_PIPELINE_SOURCES}
    ${INTENT_PIPELINE_HEADERS}
)
add_library(Simulacrum::IntentPipeline ALIAS intent-pipeline)

target_include_directories(intent-pipeline
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(intent-pipeline
    PUBLIC
        intent-recognizer
        action-executor
        prompt-injector
    PRIVATE
        nlohmann_json::nlohmann_json
)

target_compile_features(intent-pipeline PUBLIC cxx_std_17)
set_target_properties(intent-pipeline PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(intent-pipeline PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(INTENT_PIPELINE_BUILD_TESTS "Build intent-pipeline tests" ON)
option(INTENT_PIPELINE_BUILD_EXAMPLES "Build intent-pipeline examples" ON)

if(INTENT_PIPELINE_BUILD_TESTS)
    add_executable(intent-pipeline-tests tests/test_pipeline_v5.cpp)
    target_link_libraries(intent-pipeline-tests PRIVATE intent-pipeline)
    add_test(NAME intent_pipeline_tests COMMAND intent-pipeline-tests)
endif()

if(INTENT_PIPELINE_BUILD_EXAMPLES)
    add_executable(intent-pipeline-demo examples/demo_pipeline.cpp)
    target_link_libraries(intent-pipeline-demo PRIVATE intent-pipeline)
endif()

message(STATUS "[intent-pipeline] Target configured (standalone=${INTENT_PIPELINE_STANDALONE})")
