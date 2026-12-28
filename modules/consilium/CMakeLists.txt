cmake_minimum_required(VERSION 3.16)

set(CONSILIUM_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CONSILIUM_STANDALONE ON)
endif()

get_filename_component(CONSILIUM_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

if(CONSILIUM_STANDALONE)
    project(SimulacrumConsilium LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(CONSILIUM_ENABLE_INTENTIO "Aktifkan submodule intentio" ON)
option(CONSILIUM_ENABLE_VOLUNTAS "Aktifkan submodule voluntas" ON)
option(CONSILIUM_BUILD_MEMORIA_ADAPTER "Build optional Memoria intent retriever adapter" OFF)
option(CONSILIUM_BUILD_MACHINA_ADAPTER "Build adapter embedding opsional ke Simulacrum::Machina" OFF)
option(CONSILIUM_BUILD_TESTS "Build unit & facade test consilium" ON)

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
endif()
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_path(_consilium_nlohmann_include NAMES nlohmann/json.hpp
        PATHS "${CONSILIUM_ROOT_DIR}/third-party/nlohmann_json/include"
              "${CONSILIUM_ROOT_DIR}/third-party/json/include"
              "${CMAKE_CURRENT_SOURCE_DIR}/third-party/nlohmann_json/include")
    if(_consilium_nlohmann_include)
        add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
        set_target_properties(nlohmann_json::nlohmann_json PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${_consilium_nlohmann_include}")
    elseif(CONSILIUM_STANDALONE)
        include(FetchContent)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
            FetchContent_Declare(nlohmann_json
                URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
                DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        else()
            FetchContent_Declare(nlohmann_json
                URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        endif()
        FetchContent_MakeAvailable(nlohmann_json)
    else()
        message(FATAL_ERROR "consilium membutuhkan nlohmann_json::nlohmann_json dari parent project")
    endif()
endif()

if(CONSILIUM_BUILD_TESTS)
    enable_testing()
endif()

if(CONSILIUM_ENABLE_INTENTIO AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/intentio/CMakeLists.txt")
    add_subdirectory(submodules/intentio)
endif()
if(CONSILIUM_ENABLE_VOLUNTAS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/voluntas/CMakeLists.txt")
    add_subdirectory(submodules/voluntas)
endif()

set(_consilium_has_coordinator OFF)
if(CONSILIUM_ENABLE_INTENTIO AND CONSILIUM_ENABLE_VOLUNTAS AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/orchestration/consilium-coordinator/CMakeLists.txt")
    add_subdirectory(submodules/orchestration/consilium-coordinator)
    set(_consilium_has_coordinator ON)
endif()

set(_consilium_has_memoria_adapter OFF)
if(CONSILIUM_BUILD_MEMORIA_ADAPTER)
    if(NOT CONSILIUM_ENABLE_INTENTIO OR NOT TARGET Simulacrum::Consilium::Intentio::Recognizer)
        message(FATAL_ERROR "Consilium Memoria adapter requires Intentio recognizer")
    endif()
    if(NOT TARGET Simulacrum::MemoriaCore)
        if(CONSILIUM_STANDALONE)
            set(MEMORIA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
            set(MEMORIA_BUILD_EMBEDDING_ADAPTERS OFF CACHE BOOL "" FORCE)
            add_subdirectory("${CONSILIUM_ROOT_DIR}/modules/memoria" "${CMAKE_BINARY_DIR}/memoria")
        else()
            message(FATAL_ERROR "Consilium Memoria adapter requires Simulacrum::MemoriaCore from the parent project")
        endif()
    endif()
    add_subdirectory(submodules/orchestration/memoria-adapter)
    set(_consilium_has_memoria_adapter ON)
endif()

set(_consilium_has_machina_adapter OFF)
if(CONSILIUM_BUILD_MACHINA_ADAPTER AND CONSILIUM_ENABLE_INTENTIO AND
   TARGET Simulacrum::Consilium::Intentio::Recognizer AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/orchestration/machina-adapter/CMakeLists.txt")
    if(NOT TARGET Simulacrum::Machina)
        if(CONSILIUM_STANDALONE AND NOT DEFINED MACHINA_ENABLE_LLAMA_CPP)
            set(MACHINA_ENABLE_LLAMA_CPP ON CACHE BOOL "Enable llama.cpp backend for Consilium embedding adapter" FORCE)
        endif()
        set(MACHINA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CONSILIUM_ROOT_DIR}/modules/machina" "${CMAKE_BINARY_DIR}/machina")
    endif()
    add_subdirectory(submodules/orchestration/machina-adapter)
    set(_consilium_has_machina_adapter ON)
endif()

add_library(consilium INTERFACE)
add_library(Simulacrum::Consilium ALIAS consilium)
add_library(Simulacrum::ConsiliumCore ALIAS consilium)
target_include_directories(consilium INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(consilium INTERFACE cxx_std_17)

if(CONSILIUM_ENABLE_INTENTIO AND TARGET Simulacrum::Consilium::Intentio)
    target_link_libraries(consilium INTERFACE Simulacrum::Consilium::Intentio)
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_INTENTIO=1)
else()
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_INTENTIO=0)
endif()
if(CONSILIUM_ENABLE_VOLUNTAS AND TARGET Simulacrum::Consilium::Voluntas)
    target_link_libraries(consilium INTERFACE Simulacrum::Consilium::Voluntas)
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_VOLUNTAS=1)
else()
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_VOLUNTAS=0)
endif()
if(_consilium_has_coordinator AND TARGET Simulacrum::Consilium::Coordinator)
    target_link_libraries(consilium INTERFACE Simulacrum::Consilium::Coordinator)
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_COORDINATOR=1)
else()
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_COORDINATOR=0)
endif()

if(_consilium_has_machina_adapter AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/calibrate_consilium_embedding.cpp")
    add_executable(consilium_calibration_probe tests/calibrate_consilium_embedding.cpp)
    target_link_libraries(consilium_calibration_probe PRIVATE
        Simulacrum::Consilium Simulacrum::Consilium::MachinaAdapter)
    target_compile_features(consilium_calibration_probe PRIVATE cxx_std_17)
    set_target_properties(consilium_calibration_probe PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_calibration_probe PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_facade.cpp")
    add_executable(consilium_facade_tests tests/test_consilium_facade.cpp)
    target_link_libraries(consilium_facade_tests PRIVATE Simulacrum::Consilium)
    target_compile_features(consilium_facade_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_facade_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_facade_tests COMMAND consilium_facade_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND CONSILIUM_ENABLE_INTENTIO AND
   TARGET Simulacrum::Consilium::Intentio AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_intentio_isolation.cpp")
    add_executable(consilium_intentio_isolation_tests tests/test_intentio_isolation.cpp)
    target_include_directories(consilium_intentio_isolation_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(consilium_intentio_isolation_tests PRIVATE Simulacrum::Consilium::Intentio)
    target_compile_features(consilium_intentio_isolation_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intentio_isolation_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_intentio_isolation_tests COMMAND consilium_intentio_isolation_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND CONSILIUM_ENABLE_VOLUNTAS AND
   TARGET Simulacrum::Consilium::Voluntas AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_voluntas_isolation.cpp")
    add_executable(consilium_voluntas_isolation_tests tests/test_voluntas_isolation.cpp)
    target_include_directories(consilium_voluntas_isolation_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(consilium_voluntas_isolation_tests PRIVATE Simulacrum::Consilium::Voluntas)
    target_compile_features(consilium_voluntas_isolation_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_voluntas_isolation_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_voluntas_isolation_tests COMMAND consilium_voluntas_isolation_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_behavior.cpp")
    add_executable(consilium_behavior_tests tests/test_consilium_behavior.cpp)
    find_package(Threads REQUIRED)
    target_link_libraries(consilium_behavior_tests PRIVATE Simulacrum::Consilium Threads::Threads)
    foreach(component IN ITEMS intent agenda)
        set(probe consilium_p7_${component})
        add_executable(${probe} docs/p7/${component}.cpp)
        target_link_libraries(${probe} PRIVATE Simulacrum::Consilium)
        target_compile_options(${probe} PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
        add_test(NAME ${probe} COMMAND ${probe})
    endforeach()
    target_compile_features(consilium_behavior_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_behavior_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_behavior_tests COMMAND consilium_behavior_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_e2e_loop.cpp")
    add_executable(consilium_e2e_loop_tests tests/test_consilium_e2e_loop.cpp)
    target_link_libraries(consilium_e2e_loop_tests PRIVATE Simulacrum::Consilium)
    target_compile_features(consilium_e2e_loop_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_e2e_loop_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_e2e_loop_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_e2e_loop_tests COMMAND consilium_e2e_loop_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND _consilium_has_machina_adapter AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_live_embedding.cpp")
    add_executable(consilium_live_embedding_tests tests/test_consilium_live_embedding.cpp)
    target_link_libraries(consilium_live_embedding_tests PRIVATE
        Simulacrum::Consilium Simulacrum::Consilium::MachinaAdapter)
    target_compile_features(consilium_live_embedding_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_live_embedding_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_live_embedding_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_live_embedding_tests COMMAND consilium_live_embedding_tests)
    set_tests_properties(consilium_live_embedding_tests PROPERTIES SKIP_RETURN_CODE 77)
endif()

message(STATUS "[consilium] Configured (standalone=${CONSILIUM_STANDALONE}, intentio=${CONSILIUM_ENABLE_INTENTIO}, voluntas=${CONSILIUM_ENABLE_VOLUNTAS}, coordinator=${_consilium_has_coordinator}, memoria_adapter=${_consilium_has_memoria_adapter}, machina_adapter=${_consilium_has_machina_adapter})")

if(TARGET Simulacrum::MemoriaCore AND EXISTS "${CONSILIUM_ROOT_DIR}/modules/persona/CMakeLists.txt" AND NOT CONSILIUM_STANDALONE)
    add_subdirectory(submodules/behavior)
endif()
