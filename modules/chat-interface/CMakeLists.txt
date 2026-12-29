# =============================================================================
# modules/chat-interface/CMakeLists.txt
# =============================================================================
# Simulacrum — Chat Interface Module
# =============================================================================
# Target: chat-interface (STATIC library)
#
# Tanggung jawab:
#   - TUI berbasis ncurses (ChatCLI)
#   - Text utilities (ANSI strip, UTF-8, word-wrap)
#   - Stats formatter
#
# Komponen modular:
#   - NcursesGuard      : RAII lifecycle ncurses
#   - WindowManager     : Window creation & resize
#   - ChatRenderer      : Chat pad rendering + scrolling
#   - StatsRenderer     : Stats window rendering
#   - InputHandler      : Input reading & key dispatch
#   - GenerationController : Threading & streaming
# =============================================================================
cmake_minimum_required(VERSION 3.16)

# WAJIB: Minta ncurses dengan dukungan wide-character (ncursesw)
set(CURSES_NEED_NCURSES TRUE)
set(CURSES_NEED_WIDE TRUE)

find_package(Curses REQUIRED)

if(LAM_MONOLITHIC)
    # FindCurses has no static option; pin the system .a files explicitly so
    # a fully static agent-app cannot accidentally pull Miniforge ncurses at runtime.
    set(_curses_static_dir "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
    if(EXISTS "${_curses_static_dir}/libncursesw.a"
       AND EXISTS "${_curses_static_dir}/libtinfo.a"
       AND EXISTS "${_curses_static_dir}/libformw.a")
        set(CURSES_LIBRARIES
            "${_curses_static_dir}/libncursesw.a"
            "${_curses_static_dir}/libtinfo.a"
            "${_curses_static_dir}/libformw.a"
        )
    endif()
endif()

# =============================================================================
# 1. KUMPULKAN SUMBER
# =============================================================================
# GLOB_RECURSE otomatis menangkap semua .cpp di src/
# Tidak perlu FILTER EXCLUDE lagi — file dead code sudah dihapus manual
file(GLOB_RECURSE CHAT_INTERFACE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

file(GLOB_RECURSE CHAT_INTERFACE_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp
)

# Validasi: pastikan tidak kosong
if(NOT CHAT_INTERFACE_SOURCES)
    message(FATAL_ERROR
        "[chat-interface] Tidak ada file .cpp ditemukan di "
        "${CMAKE_CURRENT_SOURCE_DIR}/src/. "
        "Periksa struktur direktori modul.")
endif()

# Debug info (muncul saat cmake -DCMAKE_VERBOSE_MAKEFILE=ON)
message(STATUS "[chat-interface] Sources : ${CHAT_INTERFACE_SOURCES}")
message(STATUS "[chat-interface] Headers : ${CHAT_INTERFACE_HEADERS}")

# =============================================================================
# 2. DEFINISI TARGET
# =============================================================================
add_library(chat-interface STATIC
    ${CHAT_INTERFACE_SOURCES}
    ${CHAT_INTERFACE_HEADERS}   # Agar muncul di IDE
)
add_library(Simulacrum::ChatInterface ALIAS chat-interface)

# =============================================================================
# 3. INCLUDE DIRECTORIES
# =============================================================================
target_include_directories(chat-interface
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CURSES_INCLUDE_DIRS}
)

# =============================================================================
# 4. LINK LIBRARIES
# =============================================================================
target_link_libraries(chat-interface
    PRIVATE
        ${CURSES_LIBRARIES}
)

# =============================================================================
# 5. COMPILE FEATURES & OPTIONS
# =============================================================================
target_compile_features(chat-interface PUBLIC cxx_std_17)

set_target_properties(chat-interface PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
    POSITION_INDEPENDENT_CODE ON
)

# =============================================================================
# 6. COMPILE DEFINITIONS
# =============================================================================
target_compile_definitions(chat-interface
    PUBLIC
        _XOPEN_SOURCE=600
        _XOPEN_SOURCE_EXTENDED
)

# =============================================================================
# 7. WARNINGS
# =============================================================================
target_compile_options(chat-interface
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
        >
)

# =============================================================================
# 8. SOURCE GROUPS (IDE organization)
# =============================================================================
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/src
    PREFIX "Source Files"
    FILES ${CHAT_INTERFACE_SOURCES}
)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/include
    PREFIX "Header Files"
    FILES ${CHAT_INTERFACE_HEADERS}
)

# =============================================================================
# 9. SUMMARY
# =============================================================================
message(STATUS "[chat-interface] Target configured: chat-interface (STATIC)")
message(STATUS "[chat-interface]   Sources  : ${CHAT_INTERFACE_SOURCES}")
message(STATUS "[chat-interface]   Headers  : ${CHAT_INTERFACE_HEADERS}")
message(STATUS "[chat-interface]   Links to : ${CURSES_LIBRARIES} (wide)")
message(STATUS "[chat-interface]   C++ std  : C++17")

# =============================================================================
# 10. UNIT TESTS (non-TTY)
# =============================================================================
option(CHAT_INTERFACE_BUILD_TESTS "Build chat-interface unit tests" ON)

if(CHAT_INTERFACE_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main.cpp)
    add_executable(chat-interface-tests tests/test_main.cpp)
    target_link_libraries(chat-interface-tests PRIVATE chat-interface)
    add_test(NAME chat_interface_tests COMMAND chat-interface-tests)
endif()