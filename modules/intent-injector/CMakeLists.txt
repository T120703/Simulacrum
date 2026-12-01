# modules/intent-injector/CMakeLists.txt
cmake_minimum_required(VERSION 3.16)

set(INTENT_INJECTOR_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(INTENT_INJECTOR_STANDALONE ON)
endif()

get_filename_component(INTENT_INJECTOR_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../ ABSOLUTE)

# ---------------------------------------------------------------------------
# Mode STANDALONE: siapkan third-party & dependensi dari nol
# ---------------------------------------------------------------------------
if(INTENT_INJECTOR_STANDALONE)
    project(intent-injector LANGUAGES CXX C)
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
        add_subdirectory(${INTENT_INJECTOR_ROOT_DIR}/third-party/llama.cpp
                         ${CMAKE_BINARY_DIR}/llama.cpp)
    endif()
endif()

# nlohmann_json harus ada SEBELUM runtime-engine (dia men-link target ini)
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
    add_subdirectory(${INTENT_INJECTOR_ROOT_DIR}/modules/runtime-engine
                     ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

# ---------------------------------------------------------------------------
# Library utama
# ---------------------------------------------------------------------------
file(GLOB_RECURSE INTENT_INJECTOR_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE INTENT_INJECTOR_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp)

if(NOT INTENT_INJECTOR_SOURCES)
    message(FATAL_ERROR "[intent-injector] Tidak ada .cpp di src/")
endif()

add_library(intent-injector STATIC
    ${INTENT_INJECTOR_SOURCES}
    ${INTENT_INJECTOR_HEADERS}
)
add_library(Simulacrum::IntentInjector ALIAS intent-injector)

target_include_directories(intent-injector
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# PUBLIC: header publik kami meng-include runtime-engine/runtime.hpp
target_link_libraries(intent-injector
    PUBLIC  runtime-engine
    PRIVATE nlohmann_json::nlohmann_json
)

target_compile_features(intent-injector PUBLIC cxx_std_17)
set_target_properties(intent-injector PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(intent-injector PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

# ---------------------------------------------------------------------------
# Tests & demo
# ---------------------------------------------------------------------------
option(INTENT_INJECTOR_BUILD_TESTS    "Build intent-injector tests"    ON)
option(INTENT_INJECTOR_BUILD_EXAMPLES "Build intent-injector demo"     ON)

if(INTENT_INJECTOR_BUILD_TESTS)
    add_executable(intent-injector-tests tests/test_main.cpp)
    target_link_libraries(intent-injector-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_tests COMMAND intent-injector-tests)

    add_executable(intent-injector-integration-tests tests/test_integration.cpp)
    target_link_libraries(intent-injector-integration-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_integration_tests COMMAND intent-injector-integration-tests)

    add_executable(intent-injector-staged-tests tests/test_staged_triggers.cpp)
    target_link_libraries(intent-injector-staged-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_staged_tests COMMAND intent-injector-staged-tests)

    add_executable(intent-injector-multi-filter-tests tests/test_multi_filter.cpp)
    target_link_libraries(intent-injector-multi-filter-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_multi_filter_tests COMMAND intent-injector-multi-filter-tests)

    add_executable(intent-injector-alias-tests tests/test_alias_injection.cpp)
    target_link_libraries(intent-injector-alias-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_alias_tests COMMAND intent-injector-alias-tests)

    add_executable(intent-injector-action-tests tests/test_action_executor.cpp)
    target_link_libraries(intent-injector-action-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_action_tests COMMAND intent-injector-action-tests)

    add_executable(intent-injector-pipeline-tests tests/test_pipeline_v5.cpp)
    target_link_libraries(intent-injector-pipeline-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_pipeline_tests COMMAND intent-injector-pipeline-tests)

endif()

if(INTENT_INJECTOR_BUILD_EXAMPLES)
    add_executable(intent-injector-demo examples/demo.cpp)
    target_link_libraries(intent-injector-demo PRIVATE intent-injector)
endif()

message(STATUS "[intent-injector] Target configured (standalone=${INTENT_INJECTOR_STANDALONE})")