cmake_minimum_required(VERSION 3.16)

set(MEMORIA_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(MEMORIA_STANDALONE ON)
endif()

if(MEMORIA_STANDALONE)
    project(SimulacrumMemoria LANGUAGES CXX C)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(MEMORIA_BUILD_TESTS "Build memoria module unit and audit tests" ON)
if(MEMORIA_BUILD_TESTS)
    enable_testing()
endif()

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 QUIET)
    if(NOT SQLite3_FOUND)
        set(_memoria_sqlite_amalg "${CMAKE_CURRENT_SOURCE_DIR}/../../third-party/sqlite-amalgamation")
        if(EXISTS "${_memoria_sqlite_amalg}/sqlite3.c")
            add_library(sqlite3-memoria-static STATIC "${_memoria_sqlite_amalg}/sqlite3.c")
            target_include_directories(sqlite3-memoria-static PUBLIC "${_memoria_sqlite_amalg}")
            set_target_properties(sqlite3-memoria-static PROPERTIES POSITION_INDEPENDENT_CODE ON)
            add_library(SQLite::SQLite3 ALIAS sqlite3-memoria-static)
        else()
            message(FATAL_ERROR "SQLite3 not found and third-party/sqlite-amalgamation is unavailable")
        endif()
    endif()
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
    if(NOT nlohmann_json_FOUND)
        include(FetchContent)
        FetchContent_Declare(
            nlohmann_json
            URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        )
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
endif()

# Level 0 primitives (Phase 0)
add_subdirectory(submodules/primitives/common-types)
add_subdirectory(submodules/primitives/locked-memory)

# Phase 1A
add_subdirectory(submodules/primitives/vector-index)
add_subdirectory(submodules/primitives/lexical-index)
add_subdirectory(submodules/primitives/hcsr-graph)

# Phase 2 primitives depend on the lower-level targets above.
add_subdirectory(submodules/primitives/schema-registry)
add_subdirectory(submodules/primitives/embedding-contract)
add_subdirectory(submodules/primitives/pinned-cache)
add_subdirectory(submodules/primitives/recall-scoring)

# Phase 3 orchestration
add_subdirectory(submodules/orchestration/memoria-engine)

# Umbrella target remains independent of llama.cpp.
add_library(memoria-core INTERFACE)
add_library(Simulacrum::MemoriaCore ALIAS memoria-core)
target_include_directories(memoria-core INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(memoria-core INTERFACE
    Simulacrum::Memoria::CommonTypes
    Simulacrum::Memoria::LockedMemory
    Simulacrum::Memoria::VectorIndex
    Simulacrum::Memoria::LexicalIndex
    Simulacrum::Memoria::HcsrGraph
    Simulacrum::Memoria::SchemaRegistry
    Simulacrum::Memoria::EmbeddingContract
    Simulacrum::Memoria::PinnedCache
    Simulacrum::Memoria::RecallScoring
    Simulacrum::Memoria::Engine
)
target_compile_features(memoria-core INTERFACE cxx_std_17)

option(MEMORIA_BUILD_EMBEDDING_ADAPTERS
       "Build the Machina embedding adapter"
       ON)

if(MEMORIA_BUILD_EMBEDDING_ADAPTERS)
    get_filename_component(MEMORIA_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    if(NOT TARGET Simulacrum::Machina)
        add_subdirectory("${MEMORIA_ROOT_DIR}/modules/machina"
                         "${CMAKE_BINARY_DIR}/machina")
    endif()

    add_subdirectory(submodules/orchestration/runtime-adapters)

    add_library(memoria INTERFACE)
    add_library(Simulacrum::Memoria ALIAS memoria)
    target_link_libraries(memoria
        INTERFACE
            Simulacrum::MemoriaCore
            Simulacrum::Memoria::MachinaAdapter
    )
    target_compile_features(memoria INTERFACE cxx_std_17)
endif()

if(MEMORIA_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_memoria_facade.cpp")
    add_executable(memoria_facade_tests tests/test_memoria_facade.cpp)
    target_link_libraries(memoria_facade_tests PRIVATE Simulacrum::MemoriaCore)
    target_compile_features(memoria_facade_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_facade_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME memoria_facade_tests COMMAND memoria_facade_tests)
    add_executable(memoria_behavior_tests tests/test_behavior.cpp)
    target_link_libraries(memoria_behavior_tests PRIVATE Simulacrum::MemoriaCore)
    add_test(NAME memoria_behavior_tests COMMAND memoria_behavior_tests
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/behavior_lam.json")
endif()

if(MEMORIA_BUILD_TESTS AND MEMORIA_BUILD_EMBEDDING_ADAPTERS)
    add_executable(memoria_machina_adapter_tests tests/test_machina_embedding_adapter.cpp)
    target_link_libraries(memoria_machina_adapter_tests PRIVATE Simulacrum::Memoria)
    target_compile_features(memoria_machina_adapter_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_machina_adapter_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME memoria_machina_adapter_tests
        COMMAND memoria_machina_adapter_tests "${CMAKE_CURRENT_SOURCE_DIR}/../../config/embedding.machina.json")
    set_tests_properties(memoria_machina_adapter_tests PROPERTIES
        SKIP_RETURN_CODE 77
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../..")
endif()
