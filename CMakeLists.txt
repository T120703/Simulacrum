cmake_minimum_required(VERSION 3.16)
project(SimulacrumModules LANGUAGES CXX C)
enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Monolithic build: one self-contained agent-app executable. All internal modules,
# llama.cpp, SQLite and ncurses are linked statically so the runtime loader cannot
# pick an incompatible Miniforge ncurses/SQLite at startup.
option(LAM_MONOLITHIC "Build agent-app as a fully static monolithic binary" ON)

if(LAM_MONOLITHIC)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(GGML_STATIC       ON  CACHE BOOL "" FORCE)
    set(CURSES_USE_STATIC_LIBS TRUE)
    set(OPENSSL_USE_STATIC_LIBS TRUE)

    add_library(sqlite3-static STATIC
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/sqlite-amalgamation/sqlite3.c
    )
    target_include_directories(sqlite3-static PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/sqlite-amalgamation
    )
    add_library(SQLite::SQLite3 ALIAS sqlite3-static)
endif()

# =============================================================================
# Shared third-party: llama.cpp
# =============================================================================
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
add_subdirectory(third-party/llama.cpp)

# =============================================================================
# nlohmann/json (needed by runtime-engine, intent-injector and prompt-injector)
# =============================================================================
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# =============================================================================
# Active modules
# =============================================================================
add_subdirectory(modules/rag-store)
add_subdirectory(modules/runtime-engine)
add_subdirectory(modules/chat-interface)
add_subdirectory(modules/intent-engine)
add_subdirectory(modules/persona-engine)
add_subdirectory(modules/memory)
add_subdirectory(modules/cognitive-engine)
add_subdirectory(modules/tts-expressive)

# =============================================================================
# Applications
# =============================================================================
add_subdirectory(apps/agent-app)

# The archived tree (src/, include/, tests/, config/, modules/llama-runtime)
# lives in legacy/ and is NOT built from this CMakeLists. Build it manually:
#   cmake -S legacy -B build-legacy && cmake --build build-legacy -j
