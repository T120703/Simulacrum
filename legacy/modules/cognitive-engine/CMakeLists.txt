cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveEngine LANGUAGES CXX C)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 QUIET)
    if(NOT SQLite3_FOUND)
        set(_sqlite_amalgamation "${CMAKE_CURRENT_SOURCE_DIR}/../../../third-party/sqlite-amalgamation")
        if(EXISTS "${_sqlite_amalgamation}/sqlite3.c")
            add_library(sqlite3-cognitive-static STATIC "${_sqlite_amalgamation}/sqlite3.c")
            target_include_directories(sqlite3-cognitive-static PUBLIC "${_sqlite_amalgamation}")
            add_library(SQLite::SQLite3 ALIAS sqlite3-cognitive-static)
        else()
            message(FATAL_ERROR "SQLite3 tidak ditemukan dan sqlite amalgamation tidak tersedia")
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

if(DEFINED COGNITIVE_ENGINE_BUILD_TESTS)
    set(_cognitive_engine_build_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
elseif(DEFINED COGNITIVE_CORE_BUILD_TESTS)
    set(_cognitive_engine_build_tests ${COGNITIVE_CORE_BUILD_TESTS})
else()
    option(COGNITIVE_ENGINE_BUILD_TESTS "Build cognitive-engine unit tests" ON)
    set(_cognitive_engine_build_tests ${COGNITIVE_ENGINE_BUILD_TESTS})
endif()
set(COGNITIVE_ENGINE_BUILD_TESTS ${_cognitive_engine_build_tests})
set(COGNITIVE_CORE_BUILD_TESTS ${_cognitive_engine_build_tests})

if(_cognitive_engine_build_tests)
    enable_testing()
endif()

add_subdirectory(submodules/primitives/tool-registry)
add_subdirectory(submodules/primitives/agent-registry)
add_subdirectory(submodules/primitives/action-protocols)
add_subdirectory(submodules/primitives/difficulty-estimator)
add_subdirectory(submodules/primitives/decision-policy)
add_subdirectory(submodules/primitives/cognitive-store)
add_subdirectory(submodules/primitives/memory-activation)
add_subdirectory(submodules/orchestration/cognitive-runtime)

add_library(cognitive-engine INTERFACE)
add_library(Simulacrum::CognitiveEngine ALIAS cognitive-engine)
add_library(Simulacrum::CognitiveCore ALIAS cognitive-engine)

target_include_directories(cognitive-engine
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(cognitive-engine
    INTERFACE
        Simulacrum::Cognitive::MemoryActivation
        Simulacrum::Cognitive::Runtime
)

target_compile_features(cognitive-engine INTERFACE cxx_std_17)

if(_cognitive_engine_build_tests)
    add_executable(cognitive_stage3_tests tests/test_cognitive_stage3.cpp)
    target_link_libraries(cognitive_stage3_tests PRIVATE Simulacrum::CognitiveEngine)
    add_test(NAME cognitive_stage3_tests COMMAND cognitive_stage3_tests)

    add_executable(cognitive_phase5_6_tests tests/test_cognitive_phase5_6.cpp)
    target_link_libraries(cognitive_phase5_6_tests PRIVATE Simulacrum::CognitiveEngine SQLite::SQLite3)
    target_compile_features(cognitive_phase5_6_tests PRIVATE cxx_std_17)
    add_test(NAME cognitive_phase5_6_tests COMMAND cognitive_phase5_6_tests)

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cognitive_stage1.cpp)
        add_executable(cognitive_stage1_tests tests/test_cognitive_stage1.cpp)
        target_link_libraries(cognitive_stage1_tests PRIVATE Simulacrum::CognitiveEngine SQLite::SQLite3)
        target_compile_features(cognitive_stage1_tests PRIVATE cxx_std_17)
        add_test(NAME cognitive_stage1_tests COMMAND cognitive_stage1_tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cognitive_stage2.cpp)
        add_executable(cognitive_stage2_tests tests/test_cognitive_stage2.cpp)
        target_link_libraries(cognitive_stage2_tests PRIVATE Simulacrum::CognitiveEngine SQLite::SQLite3)
        target_compile_features(cognitive_stage2_tests PRIVATE cxx_std_17)
        add_test(NAME cognitive_stage2_tests COMMAND cognitive_stage2_tests)
    endif()
endif()
