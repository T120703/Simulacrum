cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveStore LANGUAGES CXX C)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 QUIET)
    if(NOT SQLite3_FOUND)
        set(_sqlite_amalgamation "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../third-party/sqlite-amalgamation")
        if(EXISTS "${_sqlite_amalgamation}/sqlite3.c")
            add_library(sqlite3-cognitive-static STATIC "${_sqlite_amalgamation}/sqlite3.c")
            target_include_directories(sqlite3-cognitive-static PUBLIC "${_sqlite_amalgamation}")
            add_library(SQLite::SQLite3 ALIAS sqlite3-cognitive-static)
        else()
            message(FATAL_ERROR "SQLite3 not found and sqlite amalgamation is unavailable")
        endif()
    endif()
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json REQUIRED)
endif()

add_library(cognitive-store STATIC src/cognitive_store.cpp)
add_library(Simulacrum::Cognitive::Store ALIAS cognitive-store)

target_include_directories(cognitive-store
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(cognitive-store
    PUBLIC
        nlohmann_json::nlohmann_json
        Simulacrum::Cognitive::DifficultyEstimator
        Simulacrum::Cognitive::DecisionPolicy
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(cognitive-store PUBLIC cxx_std_17)
set_target_properties(cognitive-store PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(cognitive-store PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_build_cognitive_store_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
else()
    option(COGNITIVE_STORE_BUILD_TESTS "Build cognitive-store unit tests" ON)
    set(_build_cognitive_store_tests ${COGNITIVE_STORE_BUILD_TESTS})
endif()

if(_build_cognitive_store_tests)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        enable_testing()
    endif()
    add_executable(cognitive_store_tests tests/test_cognitive_store.cpp)
    target_link_libraries(cognitive_store_tests PRIVATE Simulacrum::Cognitive::Store)
    target_compile_features(cognitive_store_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_store_tests COMMAND cognitive_store_tests)
endif()
