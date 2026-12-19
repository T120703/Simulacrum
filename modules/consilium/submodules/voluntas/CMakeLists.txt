if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 QUIET)
    if(NOT TARGET SQLite::SQLite3)
        get_filename_component(_voluntas_repo_root
            "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
        set(_voluntas_sqlite_amalg "${_voluntas_repo_root}/third-party/sqlite-amalgamation")
        if(EXISTS "${_voluntas_sqlite_amalg}/sqlite3.c")
            enable_language(C)
            add_library(sqlite3-consilium-static STATIC "${_voluntas_sqlite_amalg}/sqlite3.c")
            target_include_directories(sqlite3-consilium-static PUBLIC "${_voluntas_sqlite_amalg}")
            set_target_properties(sqlite3-consilium-static PROPERTIES POSITION_INDEPENDENT_CODE ON)
            add_library(SQLite::SQLite3 ALIAS sqlite3-consilium-static)
        else()
            message(FATAL_ERROR "SQLite3 was not found and sqlite-amalgamation is unavailable")
        endif()
    endif()
endif()

get_filename_component(_voluntas_repo_root
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
    if(NOT TARGET nlohmann_json::nlohmann_json)
        find_path(_voluntas_nlohmann_include NAMES nlohmann/json.hpp
            PATHS "${_voluntas_repo_root}/third-party/nlohmann_json/include"
                  "${_voluntas_repo_root}/third-party/json/include")
        if(_voluntas_nlohmann_include)
            add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
            set_target_properties(nlohmann_json::nlohmann_json PROPERTIES
                INTERFACE_INCLUDE_DIRECTORIES "${_voluntas_nlohmann_include}")
        else()
            message(FATAL_ERROR "voluntas requires nlohmann_json::nlohmann_json")
        endif()
    endif()
endif()

add_subdirectory(primitives/voluntas-types)
add_subdirectory(primitives/agenda-store)
add_subdirectory(orchestration/voluntas-runtime)
