cmake_minimum_required(VERSION 3.16)

set(MEMORY_MODULE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(MEMORY_MODULE_STANDALONE ON)
endif()

get_filename_component(MEMORY_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../ ABSOLUTE)

if(MEMORY_MODULE_STANDALONE)
    project(memory LANGUAGES CXX C)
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
        add_subdirectory(${MEMORY_ROOT_DIR}/third-party/llama.cpp
                         ${CMAKE_BINARY_DIR}/llama.cpp)
    endif()
endif()

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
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

if(NOT TARGET machina)
    set(MACHINA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${MEMORY_ROOT_DIR}/modules/machina
                     ${CMAKE_BINARY_DIR}/machina)
endif()

if(NOT TARGET rag-store)
    set(RAG_STORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${MEMORY_ROOT_DIR}/legacy/modules/rag-store
                     ${CMAKE_BINARY_DIR}/rag-store)
endif()

# Tahap 1 sources (Tahap 2-4 akan ditambahkan di daftar ini)
set(MEMORY_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/config/memory_config.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/embedding/machina_embedding_adapter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/template/template_registry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/security/fingerprint_guard.cpp
    # Tahap 2
    ${CMAKE_CURRENT_SOURCE_DIR}/src/storage/main_coordinator_db.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/storage/shard_store_manager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/storage/search_index_manager.cpp
    # Tahap 3
    ${CMAKE_CURRENT_SOURCE_DIR}/src/graph/hcsr_graph_index.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/memory_store.cpp
)

set(MEMORY_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/memory_status.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/memory_types.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/memory_config.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/embedding_adapter.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/machina_embedding_adapter.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/template_registry.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/fingerprint_guard.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/memory/memory_store.hpp
)

add_library(memory STATIC
    ${MEMORY_SOURCES}
    ${MEMORY_HEADERS}
)
add_library(Simulacrum::Memory ALIAS memory)

target_include_directories(memory
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(memory
    PUBLIC
        nlohmann_json::nlohmann_json
    PRIVATE
        Simulacrum::Machina
        Simulacrum::RagStore
        SQLite::SQLite3
)

target_compile_features(memory PUBLIC cxx_std_17)
set_target_properties(memory PROPERTIES
    CXX_STANDARD             17
    CXX_STANDARD_REQUIRED    ON
    CXX_EXTENSIONS           OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(memory
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
        >
)

option(MEMORY_BUILD_TESTS "Build memory module tests" ON)

if(MEMORY_BUILD_TESTS)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage1.cpp)
        add_executable(memory-stage1-tests tests/test_stage1.cpp)
        target_link_libraries(memory-stage1-tests PRIVATE Simulacrum::Memory)
        add_test(NAME memory_stage1_tests COMMAND memory-stage1-tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage2.cpp)
        add_executable(memory-stage2-tests tests/test_stage2.cpp)
        target_include_directories(memory-stage2-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(memory-stage2-tests PRIVATE Simulacrum::Memory Simulacrum::RagStore SQLite::SQLite3)
        add_test(NAME memory_stage2_tests COMMAND memory-stage2-tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage3.cpp)
        add_executable(memory-stage3-tests tests/test_stage3.cpp)
        target_include_directories(memory-stage3-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(memory-stage3-tests PRIVATE Simulacrum::Memory SQLite::SQLite3)
        add_test(NAME memory_stage3_tests COMMAND memory-stage3-tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage4.cpp)
        add_executable(memory-stage4-tests tests/test_stage4.cpp)
        target_link_libraries(memory-stage4-tests PRIVATE Simulacrum::Memory)
        add_test(NAME memory_stage4_tests COMMAND memory-stage4-tests)
    endif()

    add_executable(memory-machina-embedding-tests tests/test_machina_embedding_adapter.cpp)
    target_link_libraries(memory-machina-embedding-tests PRIVATE Simulacrum::Memory)
    add_test(NAME memory_machina_embedding_adapter
        COMMAND memory-machina-embedding-tests "${MEMORY_ROOT_DIR}/config/embedding.machina.json")
    set_tests_properties(memory_machina_embedding_adapter PROPERTIES
        SKIP_RETURN_CODE 77
        WORKING_DIRECTORY "${MEMORY_ROOT_DIR}")
endif()
