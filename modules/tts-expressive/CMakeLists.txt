cmake_minimum_required(VERSION 3.16)

set(TTS_EXPRESSIVE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(TTS_EXPRESSIVE_STANDALONE ON)
endif()

get_filename_component(TTS_ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../ ABSOLUTE)

if(TTS_EXPRESSIVE_STANDALONE)
    project(tts-expressive LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

# SQLite3 (pakai amalgamation milik Simulacrum jika ada, fallback ke sistem)
if(NOT TARGET SQLite::SQLite3)
    if(EXISTS "${TTS_ROOT_DIR}/third-party/sqlite-amalgamation/sqlite3.c")
        add_library(tts-sqlite3-static STATIC
            ${TTS_ROOT_DIR}/third-party/sqlite-amalgamation/sqlite3.c
        )
        target_include_directories(tts-sqlite3-static PUBLIC
            ${TTS_ROOT_DIR}/third-party/sqlite-amalgamation
        )
        add_library(SQLite::SQLite3 ALIAS tts-sqlite3-static)
    else()
        find_package(SQLite3 REQUIRED)
    endif()
endif()

find_package(Threads REQUIRED)
find_package(ALSA QUIET)

# Sherpa-ONNX (opsional — jika belum ada, modul tetap build dengan MockSynthesizer)
option(TTS_EXPRESSIVE_ENABLE_SHERPA "Enable sherpa-onnx VITS backend" OFF)
set(SHERPA_ONNX_ROOT "" CACHE PATH "Path ke prebuilt sherpa-onnx (berisi include/ dan lib/)")

set(TTS_SHERPA_LIBS "")
set(TTS_SHERPA_INC "")
set(TTS_HAS_SHERPA OFF)

if(TTS_EXPRESSIVE_ENABLE_SHERPA)

    if(SHERPA_ONNX_ROOT)
        find_library(TTS_SHERPA_LIB NAMES sherpa-onnx-c-api
            PATHS "${SHERPA_ONNX_ROOT}/lib" NO_DEFAULT_PATH)
        find_library(TTS_ORT_LIB NAMES onnxruntime
            PATHS "${SHERPA_ONNX_ROOT}/lib" NO_DEFAULT_PATH)
        if(TTS_SHERPA_LIB AND TTS_ORT_LIB)
            set(TTS_SHERPA_INC "${SHERPA_ONNX_ROOT}/include")
            set(TTS_SHERPA_LIBS "${TTS_SHERPA_LIB}" "${TTS_ORT_LIB}")
            set(TTS_HAS_SHERPA ON)
        else()
            message(WARNING "[tts-expressive] SHERPA_ONNX_ROOT tidak berisi libsherpa-onnx-c-api/libonnxruntime")
        endif()
    elseif(EXISTS "${TTS_ROOT_DIR}/third-party/sherpa-onnx/CMakeLists.txt")
        if(NOT TARGET sherpa-onnx-c-api)
            set(SHERPA_ONNX_ENABLE_C_API ON  CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_BINARY OFF CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_PYTHON OFF CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_PORTAUDIO OFF CACHE BOOL "" FORCE)
            add_subdirectory("${TTS_ROOT_DIR}/third-party/sherpa-onnx"
                             "${CMAKE_BINARY_DIR}/sherpa-onnx")
        endif()
        set(TTS_SHERPA_INC "${TTS_ROOT_DIR}/third-party/sherpa-onnx")
        set(TTS_SHERPA_LIBS sherpa-onnx-c-api)
        set(TTS_HAS_SHERPA ON)
    else()
        message(STATUS "[tts-expressive] sherpa-onnx tidak ditemukan -> build dalam mode MockSynthesizer")
    endif()
endif()

add_library(tts-expressive STATIC
    src/prosody_planner.cpp
    src/audio_cache.cpp
    src/audio_player.cpp
    src/tts_engine.cpp
)
add_library(Simulacrum::TtsExpressive ALIAS tts-expressive)

target_include_directories(tts-expressive
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(tts-expressive
    PRIVATE
        SQLite::SQLite3
        Threads::Threads
)

if(ALSA_FOUND)
    target_compile_definitions(tts-expressive PRIVATE TTS_EXPRESSIVE_HAS_ALSA=1)
    target_link_libraries(tts-expressive PRIVATE ALSA::ALSA)
    message(STATUS "[tts-expressive] Speaker backend: ALSA (libasound)")
else()
    message(STATUS "[tts-expressive] Speaker backend: Pipe fallback (pw-cat/paplay/aplay)")
endif()

if(TTS_HAS_SHERPA)
    target_compile_definitions(tts-expressive PUBLIC TTS_EXPRESSIVE_HAS_SHERPA=1)
    target_include_directories(tts-expressive PRIVATE "${TTS_SHERPA_INC}")
    target_link_libraries(tts-expressive PUBLIC ${TTS_SHERPA_LIBS})
endif()

target_compile_features(tts-expressive PUBLIC cxx_std_17)
set_target_properties(tts-expressive PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_options(tts-expressive PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

# Unit tests & CLI tool
add_executable(tts-expressive-tests tests/test_tts_expressive.cpp)
target_link_libraries(tts-expressive-tests PRIVATE tts-expressive)
add_test(NAME tts_expressive_tests COMMAND tts-expressive-tests)

add_executable(tts-cli examples/tts_cli.cpp)
target_link_libraries(tts-cli PRIVATE tts-expressive)
if(TTS_HAS_SHERPA AND SHERPA_ONNX_ROOT)
    set_target_properties(tts-cli PROPERTIES BUILD_RPATH "${SHERPA_ONNX_ROOT}/lib")
endif()
