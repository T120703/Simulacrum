cmake_minimum_required(VERSION 3.16)

set(RAG_STORE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(RAG_STORE_STANDALONE ON)
endif()

if(RAG_STORE_STANDALONE)
    project(rag-store LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

set(RAG_STORE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/config/store_config.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/manager/ram_estimator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/manager/store_lease.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/manager/store_manager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/storage/ephemeral_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/storage/sqlite_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/store/rag_store.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/vector/vector_table.cpp
)

set(RAG_STORE_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/rag-store/store_status.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/rag-store/metadata.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/rag-store/store_config.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/rag-store/store_types.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/rag-store/rag_store.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/rag-store/store_manager.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/common/locked_buffer.hpp
)

add_library(rag-store STATIC
    ${RAG_STORE_SOURCES}
    ${RAG_STORE_HEADERS}
)
add_library(Simulacrum::RagStore ALIAS rag-store)

target_include_directories(rag-store
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(rag-store
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(rag-store PUBLIC cxx_std_17)
set_target_properties(rag-store PROPERTIES
    CXX_STANDARD             17
    CXX_STANDARD_REQUIRED    ON
    CXX_EXTENSIONS           OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(rag-store
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
        >
)

option(RAG_STORE_BUILD_TESTS "Build rag-store unit and usage tests" ON)

if(RAG_STORE_BUILD_TESTS)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main.cpp)
        add_executable(rag-store-tests tests/test_main.cpp)
        target_link_libraries(rag-store-tests PRIVATE Simulacrum::RagStore SQLite::SQLite3)
        add_test(NAME rag_store_tests COMMAND rag-store-tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_usage.cpp)
        add_executable(rag-store-usage-tests tests/test_usage.cpp)
        target_link_libraries(rag-store-usage-tests PRIVATE Simulacrum::RagStore)
        add_test(NAME rag_store_usage_tests COMMAND rag-store-usage-tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_audit_suite.cpp)
        add_executable(rag-store-audit-tests tests/test_audit_suite.cpp)
        target_link_libraries(rag-store-audit-tests PRIVATE Simulacrum::RagStore SQLite::SQLite3)
        add_test(NAME rag_store_audit_tests COMMAND rag-store-audit-tests)
    endif()
endif()
