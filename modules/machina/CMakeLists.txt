cmake_minimum_required(VERSION 3.16)

set(MACHINA_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(MACHINA_STANDALONE ON)
endif()
get_filename_component(MACHINA_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

if(MACHINA_STANDALONE)
    project(machina LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(MACHINA_ENABLE_LLAMA_CPP "Enable llama.cpp backend" OFF)
option(MACHINA_ENABLE_OPEN_RKNPU2 "Enable open_rknpu2 backend" OFF)
option(MACHINA_ENABLE_SHERPA_ONNX "Enable sherpa-onnx backend" OFF)
option(MACHINA_ENABLE_OPENAI_API "Enable OpenAI-compatible HTTP API backend" ON)
option(MACHINA_BUILD_TESTS "Build machina core tests" ON)
set(MACHINA_SHERPA_ONNX_ROOT "" CACHE PATH "Prebuilt sherpa-onnx SDK root")

find_package(Threads REQUIRED)
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
endif()
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_path(_machina_nlohmann_include NAMES nlohmann/json.hpp
        PATHS "${MACHINA_ROOT_DIR}/third-party/nlohmann_json/include"
              "${MACHINA_ROOT_DIR}/third-party/json/include"
              "${CMAKE_CURRENT_SOURCE_DIR}/third-party/nlohmann_json/include")
    if(_machina_nlohmann_include)
        add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
        set_target_properties(nlohmann_json::nlohmann_json PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_machina_nlohmann_include}")
    elseif(MACHINA_STANDALONE)
        include(FetchContent)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
            FetchContent_Declare(nlohmann_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        else()
            FetchContent_Declare(nlohmann_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        endif()
        FetchContent_MakeAvailable(nlohmann_json)
    else()
        message(FATAL_ERROR "machina requires nlohmann_json::nlohmann_json from its parent project")
    endif()
endif()

add_library(machina STATIC
    src/orchestra/driver_registry.cpp
    src/orchestra/machina.cpp
    src/orchestra/machina_impl.cpp
    src/primitive/config_loader.cpp
    src/primitive/event_pipeline.cpp
    src/primitive/prompt_cache.cpp
)
add_library(Simulacrum::Machina ALIAS machina)
target_include_directories(machina PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(machina PUBLIC cxx_std_17)
target_link_libraries(machina PUBLIC Threads::Threads PRIVATE nlohmann_json::nlohmann_json)
set_target_properties(machina PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(machina PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)

if(MACHINA_ENABLE_LLAMA_CPP)
    set(_llama_sources
        src/backends/llama_cpp/llama_backend_lifecycle.cpp
        src/backends/llama_cpp/llama_context.cpp
        src/backends/llama_cpp/llama_driver.cpp
        src/backends/llama_cpp/llama_embedding_instance.cpp
        src/backends/llama_cpp/llama_llm_instance.cpp
        src/backends/llama_cpp/llama_model_store.cpp
        src/backends/llama_cpp/llama_tokenizer.cpp)
    if(NOT TARGET llama)
        set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_COMMON ON CACHE BOOL "" FORCE)
        add_subdirectory("${MACHINA_ROOT_DIR}/third-party/llama.cpp" "${CMAKE_BINARY_DIR}/llama.cpp")
    endif()
    target_sources(machina PRIVATE ${_llama_sources})
    target_compile_definitions(machina PRIVATE MACHINA_HAS_LLAMA_CPP=1)
    target_include_directories(machina SYSTEM PRIVATE "${MACHINA_ROOT_DIR}/third-party/llama.cpp/include" "${MACHINA_ROOT_DIR}/third-party/llama.cpp/common")
    target_link_libraries(machina PRIVATE llama llama-common)
endif()

if(MACHINA_ENABLE_OPEN_RKNPU2)
    file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/backends/open_rknpu2/*.cpp")
    if(NOT _sources)
        message(FATAL_ERROR "MACHINA_ENABLE_OPEN_RKNPU2=ON but open_rknpu2 adapter sources are absent")
    endif()
    if(NOT TARGET open-rknpu2-staticlib-imported)
        find_program(MACHINA_CARGO_EXECUTABLE cargo)
        set(OPEN_RKNPU2_ROOT "${MACHINA_ROOT_DIR}/third-party/open_rknpu2_lm_infer")
        if(NOT MACHINA_CARGO_EXECUTABLE OR NOT EXISTS "${OPEN_RKNPU2_ROOT}/Cargo.toml")
            message(FATAL_ERROR "MACHINA_ENABLE_OPEN_RKNPU2=ON requires cargo and ${OPEN_RKNPU2_ROOT}/Cargo.toml")
        endif()
        file(GLOB_RECURSE OPEN_RKNPU2_INPUTS CONFIGURE_DEPENDS
            "${OPEN_RKNPU2_ROOT}/src/*.rs"
            "${OPEN_RKNPU2_ROOT}/include/*.h"
            "${OPEN_RKNPU2_ROOT}/build.rs"
            "${OPEN_RKNPU2_ROOT}/native/rk_npu_matmul/include/*"
            "${OPEN_RKNPU2_ROOT}/native/rk_npu_matmul/src/*"
            "${OPEN_RKNPU2_ROOT}/native/cpu_kernels/*")
        set(OPEN_RKNPU2_LIBRARY "${OPEN_RKNPU2_ROOT}/target/ffi-release/libopen_rknpu2_lm_infer.a")
        add_custom_command(OUTPUT "${OPEN_RKNPU2_LIBRARY}"
            COMMAND "${MACHINA_CARGO_EXECUTABLE}" build --profile ffi-release --locked --lib
                    --manifest-path "${OPEN_RKNPU2_ROOT}/Cargo.toml"
            WORKING_DIRECTORY "${OPEN_RKNPU2_ROOT}"
            DEPENDS "${OPEN_RKNPU2_ROOT}/Cargo.toml" "${OPEN_RKNPU2_ROOT}/Cargo.lock" ${OPEN_RKNPU2_INPUTS}
            COMMENT "Building open_rknpu2 Rust C ABI library"
            VERBATIM)
        add_custom_target(open-rknpu2-staticlib DEPENDS "${OPEN_RKNPU2_LIBRARY}")
        add_library(open-rknpu2-staticlib-imported STATIC IMPORTED GLOBAL)
        set_target_properties(open-rknpu2-staticlib-imported PROPERTIES
            IMPORTED_LOCATION "${OPEN_RKNPU2_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${OPEN_RKNPU2_ROOT}/include")
    endif()
    find_package(OpenMP REQUIRED COMPONENTS CXX)
    target_sources(machina PRIVATE ${_sources})
    target_compile_definitions(machina PRIVATE MACHINA_HAS_OPEN_RKNPU2=1)
    target_link_libraries(machina PRIVATE open-rknpu2-staticlib-imported OpenMP::OpenMP_CXX ${CMAKE_DL_LIBS} m)
    if(TARGET open-rknpu2-staticlib)
        add_dependencies(machina open-rknpu2-staticlib)
    endif()
endif()

if(MACHINA_ENABLE_SHERPA_ONNX)
    file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/backends/sherpa_onnx/*.cpp")
    if(NOT _sources)
        message(FATAL_ERROR "MACHINA_ENABLE_SHERPA_ONNX=ON but sherpa adapter sources are absent")
    endif()
    set(_sherpa_link_libs "")
    set(_sherpa_include_dir "")
    if(MACHINA_SHERPA_ONNX_ROOT)
        find_library(_sherpa_c NAMES sherpa-onnx-c-api PATHS "${MACHINA_SHERPA_ONNX_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        find_library(_onnxruntime NAMES onnxruntime PATHS "${MACHINA_SHERPA_ONNX_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        set(_sherpa_include_dir "${MACHINA_SHERPA_ONNX_ROOT}/include")
        list(APPEND _sherpa_link_libs "${_sherpa_c}" "${_onnxruntime}")
    elseif(TARGET sherpa-onnx-c-api)
        set(_sherpa_include_dir "${MACHINA_ROOT_DIR}/third-party/sherpa-onnx")
        list(APPEND _sherpa_link_libs sherpa-onnx-c-api)
    elseif(EXISTS "${MACHINA_ROOT_DIR}/third-party/sherpa-onnx/CMakeLists.txt")
        set(SHERPA_ONNX_ENABLE_C_API ON CACHE BOOL "" FORCE)
        set(SHERPA_ONNX_ENABLE_TTS ON CACHE BOOL "" FORCE)
        set(SHERPA_ONNX_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
        set(SHERPA_ONNX_ENABLE_PYTHON OFF CACHE BOOL "" FORCE)
        set(SHERPA_ONNX_ENABLE_BINARY OFF CACHE BOOL "" FORCE)
        set(SHERPA_ONNX_ENABLE_PORTAUDIO OFF CACHE BOOL "" FORCE)
        add_subdirectory("${MACHINA_ROOT_DIR}/third-party/sherpa-onnx" "${CMAKE_BINARY_DIR}/sherpa-onnx")
        set(_sherpa_include_dir "${MACHINA_ROOT_DIR}/third-party/sherpa-onnx")
        list(APPEND _sherpa_link_libs sherpa-onnx-c-api)
    else()
        message(FATAL_ERROR "MACHINA_ENABLE_SHERPA_ONNX=ON requires MACHINA_SHERPA_ONNX_ROOT or third-party/sherpa-onnx")
    endif()
    target_sources(machina PRIVATE ${_sources})
    target_compile_definitions(machina PRIVATE MACHINA_HAS_SHERPA_ONNX=1)
    target_include_directories(machina PRIVATE "${_sherpa_include_dir}")
    target_link_libraries(machina PRIVATE ${_sherpa_link_libs})
endif()

if(MACHINA_ENABLE_OPENAI_API)
    find_package(CURL REQUIRED)
    target_sources(machina PRIVATE src/backends/openai_api/openai_api_driver.cpp)
    target_compile_definitions(machina PRIVATE MACHINA_HAS_OPENAI_API=1)
    target_link_libraries(machina PRIVATE CURL::libcurl)
endif()

if(MACHINA_BUILD_TESTS)
    add_executable(machina-core-tests tests/test_machina_core.cpp)
    target_include_directories(machina-core-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(machina-core-tests PRIVATE Simulacrum::Machina)
    set_target_properties(machina-core-tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(machina-core-tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME machina_core_tests COMMAND machina-core-tests)

    if(MACHINA_ENABLE_LLAMA_CPP)
        add_executable(machina-llama-tests tests/test_machina_llama.cpp)
        target_include_directories(machina-llama-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_include_directories(machina-llama-tests SYSTEM PRIVATE
            "${MACHINA_ROOT_DIR}/third-party/llama.cpp/include"
            "${MACHINA_ROOT_DIR}/third-party/llama.cpp/ggml/include")
        target_link_libraries(machina-llama-tests PRIVATE Simulacrum::Machina)
        set_target_properties(machina-llama-tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(machina-llama-tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
        add_test(NAME machina_llama_tests COMMAND machina-llama-tests)
        set_tests_properties(machina_llama_tests PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    if(MACHINA_ENABLE_OPEN_RKNPU2)
        add_executable(machina-open-rknpu2-smoke tests/test_machina_open_rknpu2_smoke.cpp)
        target_link_libraries(machina-open-rknpu2-smoke PRIVATE Simulacrum::Machina)
        set_target_properties(machina-open-rknpu2-smoke PROPERTIES
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(machina-open-rknpu2-smoke PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
        add_test(NAME machina_open_rknpu2_smoke COMMAND machina-open-rknpu2-smoke)
        set_tests_properties(machina_open_rknpu2_smoke PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    if(MACHINA_ENABLE_SHERPA_ONNX)
        add_executable(machina-sherpa-smoke tests/test_machina_sherpa_smoke.cpp)
        target_include_directories(machina-sherpa-smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(machina-sherpa-smoke PRIVATE Simulacrum::Machina)
        set_target_properties(machina-sherpa-smoke PROPERTIES
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(machina-sherpa-smoke PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
        add_test(NAME machina_sherpa_smoke COMMAND machina-sherpa-smoke)
        set_tests_properties(machina_sherpa_smoke PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    if(MACHINA_ENABLE_OPENAI_API)
        add_executable(machina-openai-api-tests tests/test_machina_openai_api.cpp)
        target_link_libraries(machina-openai-api-tests PRIVATE Simulacrum::Machina nlohmann_json::nlohmann_json)
        set_target_properties(machina-openai-api-tests PROPERTIES
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(machina-openai-api-tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
        add_test(NAME machina_openai_api_tests COMMAND machina-openai-api-tests)
    endif()
endif()
