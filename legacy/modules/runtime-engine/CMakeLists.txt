cmake_minimum_required(VERSION 3.16)

# Deteksi apakah modul ini dibangun sebagai bagian dari root project atau secara terpisah.
# Saat di-add_subdirectory, CMAKE_SOURCE_DIR menunjuk ke root proyek induk.
# Saat dijalankan secara mandiri (cmake -S . -B build), CMAKE_SOURCE_DIR == CMAKE_CURRENT_SOURCE_DIR.
set(RUNTIME_ENGINE_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(RUNTIME_ENGINE_STANDALONE ON)
endif()

# Root proyek induk (parent dari modules/runtime-engine).
get_filename_component(RUNTIME_ENGINE_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../ ABSOLUTE)

# ---------------------------------------------------------------------------
# Mode STANDALONE: konfigurasi proyek, third-party, dan dependensi dari nol.
# ---------------------------------------------------------------------------
if(RUNTIME_ENGINE_STANDALONE)
    project(runtime-engine LANGUAGES CXX C)
    enable_testing()

    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    # llama.cpp sebagai third-party
    set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
    add_subdirectory(${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp
                     ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/build)

    # nlohmann_json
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

# ---------------------------------------------------------------------------
# Sumber code runtime-engine
# ---------------------------------------------------------------------------
file(GLOB_RECURSE RUNTIME_ENGINE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)
file(GLOB_RECURSE RUNTIME_ENGINE_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp
)

option(RUNTIME_ENGINE_ENABLE_LLAMA_CPP   "Enable llama.cpp backend (LLM & Embedding)" ON)
option(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX "Enable sherpa-onnx backend (STT & TTS)" OFF)
option(RUNTIME_ENGINE_ENABLE_OPEN_RKNPU2 "Enable open_rknpu2 Rust backend" ON)
set(SHERPA_ONNX_ROOT "" CACHE PATH "Path ke prebuilt sherpa-onnx (berisi include/ dan lib/)")

if(RUNTIME_ENGINE_ENABLE_OPEN_RKNPU2)
    find_program(RUNTIME_ENGINE_CARGO_EXECUTABLE cargo)
    set(OPEN_RKNPU2_ROOT "${RUNTIME_ENGINE_ROOT_DIR}/third-party/open_rknpu2_lm_infer")
    if(NOT RUNTIME_ENGINE_CARGO_EXECUTABLE OR NOT EXISTS "${OPEN_RKNPU2_ROOT}/Cargo.toml")
        message(FATAL_ERROR "RUNTIME_ENGINE_ENABLE_OPEN_RKNPU2=ON memerlukan Cargo dan ${OPEN_RKNPU2_ROOT}/Cargo.toml")
    endif()
    file(GLOB_RECURSE OPEN_RKNPU2_INPUTS CONFIGURE_DEPENDS
        "${OPEN_RKNPU2_ROOT}/src/*.rs"
        "${OPEN_RKNPU2_ROOT}/include/*.h"
        "${OPEN_RKNPU2_ROOT}/build.rs"
        "${OPEN_RKNPU2_ROOT}/native/rk_npu_matmul/include/*"
        "${OPEN_RKNPU2_ROOT}/native/rk_npu_matmul/src/*"
        "${OPEN_RKNPU2_ROOT}/native/cpu_kernels/*"
    )
    set(OPEN_RKNPU2_LIBRARY "${OPEN_RKNPU2_ROOT}/target/ffi-release/libopen_rknpu2_lm_infer.a")
    add_custom_command(
        OUTPUT "${OPEN_RKNPU2_LIBRARY}"
        COMMAND "${RUNTIME_ENGINE_CARGO_EXECUTABLE}" build --profile ffi-release --locked --lib
                --manifest-path "${OPEN_RKNPU2_ROOT}/Cargo.toml"
        WORKING_DIRECTORY "${OPEN_RKNPU2_ROOT}"
        DEPENDS
            "${OPEN_RKNPU2_ROOT}/Cargo.toml"
            "${OPEN_RKNPU2_ROOT}/Cargo.lock"
            ${OPEN_RKNPU2_INPUTS}
        COMMENT "Building open_rknpu2 Rust C ABI library"
        VERBATIM
    )
    add_custom_target(open-rknpu2-staticlib DEPENDS "${OPEN_RKNPU2_LIBRARY}")
    add_library(open-rknpu2-staticlib-imported STATIC IMPORTED GLOBAL)
    set_target_properties(open-rknpu2-staticlib-imported PROPERTIES
        IMPORTED_LOCATION "${OPEN_RKNPU2_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${OPEN_RKNPU2_ROOT}/include"
    )
endif()

set(SHERPA_ONNX_LINK_LIBS "")
if(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX)
    if(SHERPA_ONNX_ROOT)
        find_library(SHERPA_ONNX_C_API_LIB NAMES sherpa-onnx-c-api
            PATHS "${SHERPA_ONNX_ROOT}/lib" NO_DEFAULT_PATH)
        find_library(ONNXRUNTIME_LIB NAMES onnxruntime
            PATHS "${SHERPA_ONNX_ROOT}/lib" NO_DEFAULT_PATH)
        if(SHERPA_ONNX_C_API_LIB AND ONNXRUNTIME_LIB)
            set(SHERPA_ONNX_INCLUDE_DIR "${SHERPA_ONNX_ROOT}/include")
            list(APPEND SHERPA_ONNX_LINK_LIBS "${SHERPA_ONNX_C_API_LIB}" "${ONNXRUNTIME_LIB}")
        else()
            message(WARNING "[runtime-engine] SHERPA_ONNX_ROOT diberikan tetapi lib sherpa-onnx-c-api/onnxruntime tidak ditemukan; backend sherpa_onnx dinonaktifkan.")
            set(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX OFF)
        endif()
    elseif(EXISTS "${RUNTIME_ENGINE_ROOT_DIR}/third-party/sherpa-onnx/CMakeLists.txt")
        if(NOT TARGET sherpa-onnx-c-api)
            set(SHERPA_ONNX_ENABLE_C_API ON  CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_BINARY OFF CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_TESTS  OFF CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_PYTHON OFF CACHE BOOL "" FORCE)
            set(SHERPA_ONNX_ENABLE_PORTAUDIO OFF CACHE BOOL "" FORCE)
            add_subdirectory("${RUNTIME_ENGINE_ROOT_DIR}/third-party/sherpa-onnx"
                             "${CMAKE_BINARY_DIR}/sherpa-onnx")
        endif()
        set(SHERPA_ONNX_INCLUDE_DIR "${RUNTIME_ENGINE_ROOT_DIR}/third-party/sherpa-onnx")
        list(APPEND SHERPA_ONNX_LINK_LIBS sherpa-onnx-c-api)
    else()
        message(WARNING "[runtime-engine] sherpa-onnx tidak ditemukan; menonaktifkan backend sherpa_onnx.")
        set(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX OFF)
    endif()
endif()

if(NOT RUNTIME_ENGINE_ENABLE_LLAMA_CPP)
    list(FILTER RUNTIME_ENGINE_SOURCES EXCLUDE REGEX "/src/backends/llama_cpp/")
endif()
if(NOT RUNTIME_ENGINE_ENABLE_SHERPA_ONNX)
    list(FILTER RUNTIME_ENGINE_SOURCES EXCLUDE REGEX "/src/backends/sherpa_onnx/")
endif()
if(NOT RUNTIME_ENGINE_ENABLE_OPEN_RKNPU2)
    list(FILTER RUNTIME_ENGINE_SOURCES EXCLUDE REGEX "/src/backends/open_rknpu2/")
endif()

if(NOT RUNTIME_ENGINE_SOURCES)
    message(FATAL_ERROR
        "[runtime-engine] Tidak ada file .cpp ditemukan di "
        "${CMAKE_CURRENT_SOURCE_DIR}/src/. "
        "Periksa struktur direktori modul.")
endif()

add_library(runtime-engine STATIC
    ${RUNTIME_ENGINE_SOURCES}
    ${RUNTIME_ENGINE_HEADERS}
)
add_library(Simulacrum::Engine ALIAS runtime-engine)

target_include_directories(runtime-engine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/include
        ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/common
)

target_link_libraries(runtime-engine
    PRIVATE
        llama
        llama-common
        nlohmann_json::nlohmann_json
)

if(RUNTIME_ENGINE_ENABLE_OPEN_RKNPU2)
    find_package(OpenMP REQUIRED COMPONENTS CXX)
    find_package(Threads REQUIRED)
    add_dependencies(runtime-engine open-rknpu2-staticlib)
    target_link_libraries(runtime-engine PRIVATE
        open-rknpu2-staticlib-imported
        OpenMP::OpenMP_CXX
        Threads::Threads
        ${CMAKE_DL_LIBS}
        m
    )
    target_compile_definitions(runtime-engine PRIVATE RUNTIME_ENGINE_HAS_OPEN_RKNPU2=1)
endif()

target_compile_features(runtime-engine PUBLIC cxx_std_17)
if(RUNTIME_ENGINE_ENABLE_LLAMA_CPP)
    target_compile_definitions(runtime-engine PRIVATE RUNTIME_ENGINE_HAS_LLAMA_CPP=1)
endif()
if(RUNTIME_ENGINE_ENABLE_SHERPA_ONNX)
    target_compile_definitions(runtime-engine PRIVATE RUNTIME_ENGINE_HAS_SHERPA_ONNX=1)
    target_include_directories(runtime-engine PRIVATE ${SHERPA_ONNX_INCLUDE_DIR})
    target_link_libraries(runtime-engine PRIVATE ${SHERPA_ONNX_LINK_LIBS})
endif()
set_target_properties(runtime-engine PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(runtime-engine
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
        >
)

# ---------------------------------------------------------------------------
# Opsional: tes runtime-engine
# ---------------------------------------------------------------------------
option(RUNTIME_ENGINE_BUILD_TESTS "Build runtime-engine tests" ON)

if(RUNTIME_ENGINE_BUILD_TESTS)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fixes.cpp)
        add_executable(runtime-engine-fix-tests
            tests/test_fixes.cpp
        )
        target_link_libraries(runtime-engine-fix-tests PRIVATE
            runtime-engine
            llama
            llama-common
        )
        target_include_directories(runtime-engine-fix-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/include
            ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/common
        )
        add_test(NAME runtime_engine_fix_tests COMMAND runtime-engine-fix-tests)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_usage.cpp)
        add_executable(runtime-engine-usage-tests
            tests/test_usage.cpp
        )
        target_link_libraries(runtime-engine-usage-tests PRIVATE
            runtime-engine
            llama
            llama-common
        )
        target_include_directories(runtime-engine-usage-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/include
            ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/common
        )
        add_test(NAME runtime_engine_usage_tests COMMAND runtime-engine-usage-tests)
    endif()

    if(RUNTIME_ENGINE_ENABLE_OPEN_RKNPU2)
        add_executable(runtime-engine-open-rknpu2-smoke
            tests/test_open_rknpu2_smoke.cpp
        )
        target_link_libraries(runtime-engine-open-rknpu2-smoke PRIVATE
            runtime-engine
            llama
            llama-common
        )
        target_include_directories(runtime-engine-open-rknpu2-smoke PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/include
            ${RUNTIME_ENGINE_ROOT_DIR}/third-party/llama.cpp/common
        )
        add_test(NAME runtime_engine_open_rknpu2_smoke COMMAND runtime-engine-open-rknpu2-smoke)
        set_tests_properties(runtime_engine_open_rknpu2_smoke PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endif()
