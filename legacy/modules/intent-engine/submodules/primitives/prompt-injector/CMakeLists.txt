# modules/prompt-injector/CMakeLists.txt
cmake_minimum_required(VERSION 3.16)

set(PROMPT_INJECTOR_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(PROMPT_INJECTOR_STANDALONE ON)
endif()

get_filename_component(PROMPT_INJECTOR_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../ ABSOLUTE)

if(PROMPT_INJECTOR_STANDALONE)
    project(prompt-injector LANGUAGES CXX C)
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
        add_subdirectory(${PROMPT_INJECTOR_ROOT_DIR}/third-party/llama.cpp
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
    add_subdirectory(${PROMPT_INJECTOR_ROOT_DIR}/legacy/modules/runtime-engine
                     ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

if(NOT TARGET intent-recognizer)
    set(INTENT_RECOGNIZER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(INTENT_RECOGNIZER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../intent-recognizer
                     ${CMAKE_BINARY_DIR}/intent-recognizer)
endif()

file(GLOB_RECURSE PROMPT_INJECTOR_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE PROMPT_INJECTOR_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp)

if(NOT PROMPT_INJECTOR_SOURCES)
    message(FATAL_ERROR "[prompt-injector] Tidak ada .cpp di src/")
endif()

add_library(prompt-injector STATIC
    ${PROMPT_INJECTOR_SOURCES}
    ${PROMPT_INJECTOR_HEADERS}
)
add_library(Simulacrum::PromptInjector ALIAS prompt-injector)

target_include_directories(prompt-injector
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(prompt-injector
    PUBLIC  intent-recognizer
    PRIVATE nlohmann_json::nlohmann_json
)

target_compile_features(prompt-injector PUBLIC cxx_std_17)
set_target_properties(prompt-injector PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(prompt-injector PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(PROMPT_INJECTOR_BUILD_TESTS "Build prompt-injector tests" ON)

if(PROMPT_INJECTOR_BUILD_TESTS)
    add_executable(prompt-injector-tests tests/test_prompt_injector.cpp)
    target_link_libraries(prompt-injector-tests PRIVATE prompt-injector)
    add_test(NAME prompt_injector_tests COMMAND prompt-injector-tests)
endif()

message(STATUS "[prompt-injector] Target configured (standalone=${PROMPT_INJECTOR_STANDALONE})")