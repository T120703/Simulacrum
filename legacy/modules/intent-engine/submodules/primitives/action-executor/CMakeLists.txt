cmake_minimum_required(VERSION 3.16)

set(ACTION_EXECUTOR_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(ACTION_EXECUTOR_STANDALONE ON)
endif()

get_filename_component(ACTION_EXECUTOR_ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../ ABSOLUTE)

if(ACTION_EXECUTOR_STANDALONE)
    project(action-executor LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    if(NOT TARGET llama)
        set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_COMMON ON CACHE BOOL "" FORCE)
        add_subdirectory(${ACTION_EXECUTOR_ROOT_DIR}/third-party/llama.cpp ${CMAKE_BINARY_DIR}/llama.cpp)
    endif()
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
    if(NOT nlohmann_json_FOUND)
        include(FetchContent)
        FetchContent_Declare(nlohmann_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
endif()

if(NOT TARGET runtime-engine)
    set(RUNTIME_ENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${ACTION_EXECUTOR_ROOT_DIR}/legacy/modules/runtime-engine ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

if(NOT TARGET intent-recognizer)
    set(INTENT_RECOGNIZER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(INTENT_RECOGNIZER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../intent-recognizer ${CMAKE_BINARY_DIR}/intent-recognizer)
endif()

file(GLOB_RECURSE ACTION_EXECUTOR_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE ACTION_EXECUTOR_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp)

if(NOT ACTION_EXECUTOR_SOURCES)
    message(FATAL_ERROR "[action-executor] Tidak ada .cpp di src/")
endif()

add_library(action-executor STATIC ${ACTION_EXECUTOR_SOURCES} ${ACTION_EXECUTOR_HEADERS})
add_library(Simulacrum::ActionExecutor ALIAS action-executor)

target_include_directories(action-executor
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(action-executor
    PUBLIC intent-recognizer
    PRIVATE nlohmann_json::nlohmann_json
)

target_compile_features(action-executor PUBLIC cxx_std_17)
set_target_properties(action-executor PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(action-executor PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(ACTION_EXECUTOR_BUILD_TESTS "Build action-executor tests" ON)
if(ACTION_EXECUTOR_BUILD_TESTS)
    add_executable(action-executor-tests tests/test_action_executor.cpp)
    target_link_libraries(action-executor-tests PRIVATE action-executor)
    add_test(NAME action_executor_tests COMMAND action-executor-tests)
endif()

message(STATUS "[action-executor] Target configured (standalone=${ACTION_EXECUTOR_STANDALONE})")
