# =============================================================================
# modules/llama-runtime/CMakeLists.txt
# =============================================================================
# LlamaSeed — Runtime Module (self-contained CMake target)
# =============================================================================
# Target: llama-runtime (STATIC library)
#
# Tanggung jawab:
#   - Wrapper C++ untuk llama.cpp (backend, model, context, sampler)
#   - Konfigurasi runtime (config loader, hierarchy, role registry)
#   - Prompt cache manager (format, disk, RAM)
#   - Utility umum (jmin JSON parser)
#
# Kontrak:
#   - Mengekspos API publik via `include/` (PUBLIC)
#   - Bergantung pada `llama` dan `llama-common` dari third-party/llama.cpp
#   - Target downstream cukup `target_link_libraries(xxx PRIVATE llama-runtime)`
#     untuk otomatis mendapatkan include path dan dependensi transitive.
# =============================================================================

cmake_minimum_required(VERSION 3.16)

# =============================================================================
# 1. KUMPULKAN SUMBER (Sources & Headers)
# =============================================================================
# Gunakan GLOB_RECURSE untuk kemudahan — cukup tambahkan file .cpp/.hpp ke
# direktori src/ atau include/, tidak perlu update CMakeLists secara manual.
# CATATAN: Jika Anda menambah file baru, jalankan ulang cmake agar GLOB ter-refresh.

file(GLOB_RECURSE LLAMA_RUNTIME_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

file(GLOB_RECURSE LLAMA_RUNTIME_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h
)

# Validasi: pastikan tidak kosong (mencegah typo path)
if(NOT LLAMA_RUNTIME_SOURCES)
    message(FATAL_ERROR
        "[llama-runtime] Tidak ada file .cpp ditemukan di "
        "${CMAKE_CURRENT_SOURCE_DIR}/src/. "
        "Periksa struktur direktori modul.")
endif()

# Debug info (hanya muncul saat cmake -DCMAKE_VERBOSE_MAKEFILE=ON)
message(STATUS "[llama-runtime] Sources : ${LLAMA_RUNTIME_SOURCES}")
message(STATUS "[llama-runtime] Headers : ${LLAMA_RUNTIME_HEADERS}")

# =============================================================================
# 2. DEFINISI TARGET
# =============================================================================
add_library(llama-runtime STATIC
    ${LLAMA_RUNTIME_SOURCES}
    ${LLAMA_RUNTIME_HEADERS}   # Dicantumkan agar muncul di IDE (VSCode/CLion/QtCreator)
)

# Alias namespace agar konsisten dengan konvensi modern CMake
add_library(LlamaSeed::Runtime ALIAS llama-runtime)

# =============================================================================
# 3. INCLUDE DIRECTORIES
# =============================================================================
# PUBLIC   : Header publik modul ini + header llama.cpp yang dibutuhkan caller
# PRIVATE  : Hanya dibutuhkan saat meng-compile modul ini sendiri

# Include publik (diekspor ke target downstream)
target_include_directories(llama-runtime
    PUBLIC
        # Header publik modul runtime (agent/runtime/*, agent/cache/*, dll)
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# Include privat (hanya untuk kompilasi internal modul)
# legacy/modules/llama-runtime -> repo root is three levels up.
get_filename_component(LLAMA_RUNTIME_REPO_ROOT
    ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)
target_include_directories(llama-runtime
    PRIVATE
        # llama.cpp core headers
        ${LLAMA_RUNTIME_REPO_ROOT}/third-party/llama.cpp/include
        # llama.cpp common utilities (chat.h, arg.h, jinja, dll)
        ${LLAMA_RUNTIME_REPO_ROOT}/third-party/llama.cpp/common
        # llama.cpp root (untuk ggml-backend.h, dll)
        ${LLAMA_RUNTIME_REPO_ROOT}/third-party/llama.cpp
)

# =============================================================================
# 4. LINK LIBRARIES
# =============================================================================
# PUBLIC : dependensi yang juga dibutuhkan target downstream (transitive)
# PRIVATE: dependensi internal modul saja

target_link_libraries(llama-runtime
    PUBLIC
        # Library inti llama.cpp — diekspor ke downstream
        llama
        # Library utilitas common llama.cpp (chat template, arg parsing, jinja)
        # CATATAN: nama target resmi di llama.cpp modern adalah `llama-common`
        #          (bukan `common` yang sudah didepresiasi)
        llama-common
    PRIVATE
        # stdc++fs diperlukan untuk std::filesystem pada compiler lama (GCC < 9)
        # Pada Termux/clang modern biasanya sudah built-in, tapi tidak rugi di-link
        $<$<AND:$<CXX_COMPILER_ID:GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:stdc++fs>
)

# =============================================================================
# 5. COMPILE FEATURES & OPTIONS
# =============================================================================
# C++17 wajib (untuk std::filesystem, std::optional, structured bindings, dll)
target_compile_features(llama-runtime PUBLIC cxx_std_17)
set_target_properties(llama-runtime PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
)

# Position Independent Code — diperlukan jika downstream ingin link ke shared lib
set_target_properties(llama-runtime PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

# =============================================================================
# 6. COMPILE DEFINITIONS & WARNINGS
# =============================================================================
# Definisikan macro untuk deteksi platform (opsional, berguna di source code)
target_compile_definitions(llama-runtime
    PRIVATE
        LLAMA_RUNTIME_BUILD=1
        # Filesystem path default (bisa di-override via config)
        LLAMA_RUNTIME_DEFAULT_CACHE_DIR=".cache/prompt_cache"
)

# Warning flags — agresif tapi tidak fatal (kecuali LLAMA_SEED_WARNINGS_AS_ERRORS=ON)
option(LLAMA_SEED_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

target_compile_options(llama-runtime
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
            -Wno-unused-variable
            -Wno-sign-compare
        >
        $<$<CXX_COMPILER_ID:MSVC>:
            /W4
            /wd4100  # unreferenced formal parameter
            /wd4189  # local variable initialized but not referenced
        >
)

if(LLAMA_SEED_WARNINGS_AS_ERRORS)
    target_compile_options(llama-runtime
        PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Werror>
            $<$<CXX_COMPILER_ID:MSVC>:/WX>
    )
endif()

# =============================================================================
# 7. SOURCE GROUPS (Organisasi tampilan di IDE)
# =============================================================================
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/src
    PREFIX "Source Files"
    FILES ${LLAMA_RUNTIME_SOURCES}
)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/include
    PREFIX "Header Files"
    FILES ${LLAMA_RUNTIME_HEADERS}
)

# =============================================================================
# 8. INSTALL RULES (Opsional — untuk packaging)
# =============================================================================
# Uncomment jika Anda ingin `make install` mengekspor library ini
# include(GNUInstallDirs)
# install(TARGETS llama-runtime
#     EXPORT LlamaSeedTargets
#     ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
#     LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
# )
# install(DIRECTORY include/
#     DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
#     FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h"
# )

# =============================================================================
# 9. TESTING INTEGRATION (Opsional)
# =============================================================================
# Jika LLAMA_SEED_BUILD_TESTS=ON di root, target test akan link ke llama-runtime
# Tidak perlu definisi di sini — cukup ekspos via PUBLIC interface di atas.

# =============================================================================
# 10. SUMMARY
# =============================================================================
message(STATUS "[llama-runtime] Target configured: llama-runtime (STATIC)")
message(STATUS "[llama-runtime]   Sources  : ${LLAMA_RUNTIME_SOURCES}")
message(STATUS "[llama-runtime]   Headers  : ${LLAMA_RUNTIME_HEADERS}")
message(STATUS "[llama-runtime]   Links to : llama, llama-common")
message(STATUS "[llama-runtime]   C++ std  : C++17")