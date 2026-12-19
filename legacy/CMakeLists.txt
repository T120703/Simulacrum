cmake_minimum_required(VERSION 3.16)
project(LlamaSeedLegacy LANGUAGES CXX C)
enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Root of the repository (legacy/ lives one level below it).
get_filename_component(LLAMA_SEED_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)

# =============================================================================
# Third-party: llama.cpp
# =============================================================================
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
add_subdirectory(${LLAMA_SEED_ROOT_DIR}/third-party/llama.cpp
                 ${CMAKE_BINARY_DIR}/llama.cpp)

# =============================================================================
# ✅ FIX: nlohmann/json dependency
# =============================================================================
# Opsi A: Jika nlohmann_json sudah terinstall di sistem
find_package(nlohmann_json QUIET)

# Opsi B: Fallback ke FetchContent jika tidak ditemukan
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# =============================================================================
# Module: llama-runtime (arsip, kini di legacy/modules)
# =============================================================================
add_subdirectory(modules/llama-runtime)

# Dependensi executable lama. Chat interface tetap tersedia di root.
add_subdirectory(${LLAMA_SEED_ROOT_DIR}/legacy/modules/rag-store
                 ${CMAKE_BINARY_DIR}/rag-store)
add_subdirectory(${LLAMA_SEED_ROOT_DIR}/legacy/modules/runtime-engine
                 ${CMAKE_BINARY_DIR}/runtime-engine)
add_subdirectory(${LLAMA_SEED_ROOT_DIR}/modules/chat-interface
                 ${CMAKE_BINARY_DIR}/chat-interface)

# =============================================================================
# Main executable: llamaseed
# =============================================================================
add_executable(llamaseed
    # Core
    src/llama-seed/main.cpp
    src/llama-seed/core/application.cpp
    src/llama-seed/core/config_loader.cpp
    src/llama-seed/core/conversation.cpp
    src/llama-seed/core/log_capture.cpp
    src/llama-seed/core/instruction_injector.cpp
    src/llama-seed/core/intent_classifier.cpp
    src/llama-seed/core/intent_aware_injector.cpp
    src/llama-seed/core/llama_embedding_provider.cpp
    # Platform
    src/llama-seed/platform/cpu_topology.cpp
    src/llama-seed/platform/mmap_residency.cpp
    src/llama-seed/platform/performance_controller.cpp
    src/llama-seed/platform/system_info.cpp
    # Profiling
    src/llama-seed/profiling/benchmark.cpp
    src/llama-seed/profiling/device_profiler.cpp
    # CLI
    src/llama-seed/cli/startup_banner.cpp
    src/llama-seed/cli/modes/arg_parser.cpp
    src/llama-seed/cli/modes/chat_mode.cpp
    src/llama-seed/cli/modes/oneshot_mode.cpp
    src/llama-seed/cli/modes/bench_mode.cpp
    src/llama-seed/cli/modes/bench_full_mode.cpp
)

target_include_directories(llamaseed PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${LLAMA_SEED_ROOT_DIR}/third-party/llama.cpp/vendor
)

# ✅ FIX: Link nlohmann_json ke target llamaseed
target_link_libraries(llamaseed PRIVATE
    llama-runtime
    rag-store
    chat-interface
    nlohmann_json::nlohmann_json
)

# =============================================================================
# IDE organization (opsional, agar file modes/ muncul rapi di VSCode/CLion)
# =============================================================================
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/src/llama-seed
    PREFIX "Source Files\\llama-seed"
    FILES
        src/llama-seed/main.cpp
    src/llama-seed/cli/startup_banner.cpp
        src/llama-seed/core/application.cpp
    src/llama-seed/core/config_loader.cpp
        src/llama-seed/core/conversation.cpp
        src/llama-seed/core/log_capture.cpp
)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/src/llama-seed/cli/modes
    PREFIX "Source Files\\llama-seed\\modes"
    FILES
        src/llama-seed/cli/modes/arg_parser.cpp
        src/llama-seed/cli/modes/chat_mode.cpp
        src/llama-seed/cli/modes/oneshot_mode.cpp
        src/llama-seed/cli/modes/bench_mode.cpp
)

# =============================================================================
# Tests
# =============================================================================
option(LLAMA_SEED_BUILD_TESTS "Build runtime test suite" ON)
# Tambahkan di bagian tests, setelah layout-tree-tests
if(LLAMA_SEED_BUILD_TESTS)
    # Runtime tests
    if(EXISTS ${CMAKE_SOURCE_DIR}/tests/test-1.cpp)
        add_executable(llamaseed-tests tests/test-1.cpp)
        target_link_libraries(llamaseed-tests PRIVATE llama-runtime)
        add_test(NAME llamaseed_runtime_tests COMMAND llamaseed-tests)
    endif()

    # Layout tree tests
    if(EXISTS ${CMAKE_SOURCE_DIR}/tests/test_layout_tree.cpp)
        add_executable(layout-tree-tests tests/test_layout_tree.cpp)
        target_link_libraries(layout-tree-tests PRIVATE chat-interface)
        target_include_directories(layout-tree-tests PRIVATE
            ${LLAMA_SEED_ROOT_DIR}/modules/chat-interface/include
        )
        add_test(NAME layout_tree_tests COMMAND layout-tree-tests)
    endif()
    
    # ✅ BARU: IntentAwareInjector tests dengan model embedding sungguhan
    if(EXISTS ${CMAKE_SOURCE_DIR}/tests/test_intent_aware_injector.cpp)
        add_executable(intent-aware-injector-tests 
            tests/test_intent_aware_injector.cpp
            src/llama-seed/core/intent_classifier.cpp
            src/llama-seed/core/instruction_injector.cpp
            src/llama-seed/core/intent_aware_injector.cpp
            src/llama-seed/core/llama_embedding_provider.cpp
        )
        target_include_directories(intent-aware-injector-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${LLAMA_SEED_ROOT_DIR}/legacy/modules/rag-store/include
            ${CMAKE_CURRENT_SOURCE_DIR}/modules/llama-runtime/include
            ${LLAMA_SEED_ROOT_DIR}/third-party/llama.cpp/include
            ${LLAMA_SEED_ROOT_DIR}/third-party/llama.cpp/common
        )
        target_link_libraries(intent-aware-injector-tests PRIVATE
            llama-runtime
            rag-store
            llama
            llama-common
        )
        target_compile_features(intent-aware-injector-tests PRIVATE cxx_std_17)
        add_test(NAME intent_aware_injector_tests 
                 COMMAND intent-aware-injector-tests)
    endif()

endif()
