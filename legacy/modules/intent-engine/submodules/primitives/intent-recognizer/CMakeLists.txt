cmake_minimum_required(VERSION 3.16)

set(INTENT_RECOGNIZER_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(INTENT_RECOGNIZER_STANDALONE ON)
endif()

get_filename_component(INTENT_RECOGNIZER_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../ ABSOLUTE)

if(INTENT_RECOGNIZER_STANDALONE)
    project(intent-recognizer LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    if(NOT TARGET llama)
        set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
        add_subdirectory(${INTENT_RECOGNIZER_ROOT_DIR}/third-party/llama.cpp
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
    add_subdirectory(${INTENT_RECOGNIZER_ROOT_DIR}/legacy/modules/runtime-engine
                     ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

file(GLOB_RECURSE INTENT_RECOGNIZER_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE INTENT_RECOGNIZER_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp)

if(NOT INTENT_RECOGNIZER_SOURCES)
    message(FATAL_ERROR "[intent-recognizer] Tidak ada .cpp di src/")
endif()

add_library(intent-recognizer STATIC
    ${INTENT_RECOGNIZER_SOURCES}
    ${INTENT_RECOGNIZER_HEADERS}
)
add_library(Simulacrum::IntentRecognizer ALIAS intent-recognizer)

target_include_directories(intent-recognizer
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(intent-recognizer
    PUBLIC  runtime-engine
    PRIVATE nlohmann_json::nlohmann_json
)

target_compile_features(intent-recognizer PUBLIC cxx_std_17)
set_target_properties(intent-recognizer PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(intent-recognizer PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(INTENT_RECOGNIZER_BUILD_TESTS    "Build intent-recognizer tests"    ON)
option(INTENT_RECOGNIZER_BUILD_EXAMPLES "Build intent-recognizer demo"     ON)

if(INTENT_RECOGNIZER_BUILD_TESTS)
    add_executable(intent-recognizer-tests tests/test_main.cpp)
    target_link_libraries(intent-recognizer-tests PRIVATE intent-recognizer)
    add_test(NAME intent_recognizer_tests COMMAND intent-recognizer-tests)

    add_executable(intent-recognizer-integration-tests tests/test_integration.cpp)
    target_link_libraries(intent-recognizer-integration-tests PRIVATE intent-recognizer)
    add_test(NAME intent_recognizer_integration_tests COMMAND intent-recognizer-integration-tests)

    add_executable(intent-recognizer-staged-tests tests/test_staged_triggers.cpp)
    target_link_libraries(intent-recognizer-staged-tests PRIVATE intent-recognizer)
    add_test(NAME intent_recognizer_staged_tests COMMAND intent-recognizer-staged-tests)

    add_executable(intent-recognizer-multi-filter-tests tests/test_multi_filter.cpp)
    target_link_libraries(intent-recognizer-multi-filter-tests PRIVATE intent-recognizer)
    add_test(NAME intent_recognizer_multi_filter_tests COMMAND intent-recognizer-multi-filter-tests)
endif()

if(INTENT_RECOGNIZER_BUILD_EXAMPLES)
    add_executable(intent-recognizer-demo examples/demo.cpp)
    target_link_libraries(intent-recognizer-demo PRIVATE intent-recognizer)
endif()

message(STATUS "[intent-recognizer] Target configured (standalone=${INTENT_RECOGNIZER_STANDALONE})")
