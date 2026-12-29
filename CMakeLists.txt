cmake_minimum_required(VERSION 3.16)
project(SimulacrumModules LANGUAGES CXX C)
enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LAM_MONOLITHIC "Prefer static libraries for the active modules" ON)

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
# Backend options
# =============================================================================
option(MACHINA_ENABLE_LLAMA_CPP "Enable llama.cpp backend in Machina" ON)
option(CONSILIUM_BUILD_MEMORIA_ADAPTER "Connect Consilium to Memoria" ON)
option(CONSILIUM_BUILD_MACHINA_ADAPTER "Connect Consilium to Machina" ON)

# =============================================================================
# Shared third-party: llama.cpp
# =============================================================================
if(MACHINA_ENABLE_LLAMA_CPP)
    set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
    add_subdirectory(third-party/llama.cpp)
endif()

# =============================================================================
# Shared JSON dependency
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
add_subdirectory(modules/machina)
add_subdirectory(modules/memoria)
add_subdirectory(modules/consilium)
add_subdirectory(modules/chat-interface)
add_subdirectory(modules/tts-expressive)
add_subdirectory(modules/nexus)
add_subdirectory(modules/contextus)
add_subdirectory(modules/persona)

# The previous agent and its dependencies are archived under legacy/.
add_subdirectory(apps/trace-viewer)
add_subdirectory(apps/agent)
