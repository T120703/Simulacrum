cmake_minimum_required(VERSION 3.16)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
    if(NOT nlohmann_json_FOUND)
        include(FetchContent)
        FetchContent_Declare(nlohmann_json
            URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
endif()

add_library(trace-viewer-core STATIC
    src/core/time_utils.cpp
    src/core/viewer_store.cpp
    src/core/export_formatter.cpp
)
add_library(Simulacrum::TraceViewer ALIAS trace-viewer-core)

target_include_directories(trace-viewer-core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(trace-viewer-core
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE SQLite::SQLite3
)

target_compile_features(trace-viewer-core PUBLIC cxx_std_17)
set_target_properties(trace-viewer-core PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(trace-viewer-core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

add_executable(trace-viewer
    src/cli/cli_renderer.cpp
    src/cli/main.cpp
)
target_link_libraries(trace-viewer PRIVATE trace-viewer-core)
target_compile_features(trace-viewer PRIVATE cxx_std_17)
set_target_properties(trace-viewer PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(trace-viewer PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(TRACE_VIEWER_STATIC "Link trace-viewer statically when supported" OFF)
if(TRACE_VIEWER_STATIC AND UNIX AND NOT APPLE)
    target_link_options(trace-viewer PRIVATE -static)
endif()

option(TRACE_VIEWER_BUILD_TESTS "Build trace-viewer tests" ON)
if(TRACE_VIEWER_BUILD_TESTS)
    add_executable(trace-viewer-tests tests/test_trace_viewer.cpp)
    target_link_libraries(trace-viewer-tests PRIVATE trace-viewer-core SQLite::SQLite3)
    add_test(NAME trace_viewer_tests COMMAND trace-viewer-tests)
endif()

option(TRACE_VIEWER_BUILD_GUI "Build the Dear ImGui trace-viewer GUI" ON)
if(TRACE_VIEWER_BUILD_GUI)
    set(_trace_imgui_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../third-party/imgui")
    set(_trace_imnodes_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../third-party/imnodes")
    set(_trace_glfw_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../third-party/glfw")

    if(EXISTS "${_trace_imgui_dir}/imgui.cpp" AND EXISTS "${_trace_imnodes_dir}/imnodes.cpp" AND EXISTS "${_trace_glfw_dir}/CMakeLists.txt")
        find_package(OpenGL QUIET)
        if(OpenGL_FOUND)
            set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
            set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
            set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
            add_subdirectory("${_trace_glfw_dir}" third-party/glfw)

            add_library(trace-viewer-imgui STATIC
                "${_trace_imgui_dir}/imgui.cpp"
                "${_trace_imgui_dir}/imgui_draw.cpp"
                "${_trace_imgui_dir}/imgui_tables.cpp"
                "${_trace_imgui_dir}/imgui_widgets.cpp"
                "${_trace_imgui_dir}/imgui_demo.cpp"
                "${_trace_imgui_dir}/backends/imgui_impl_glfw.cpp"
                "${_trace_imgui_dir}/backends/imgui_impl_opengl3.cpp"
                "${_trace_imnodes_dir}/imnodes.cpp"
            )
            target_include_directories(trace-viewer-imgui PUBLIC
                "${_trace_imgui_dir}"
                "${_trace_imgui_dir}/backends"
                "${_trace_imnodes_dir}"
            )
            target_link_libraries(trace-viewer-imgui PUBLIC glfw OpenGL::GL)
            target_compile_features(trace-viewer-imgui PUBLIC cxx_std_17)

            add_executable(trace-viewer-gui
                src/gui/main.cpp
                src/gui/trace_viewer_app.cpp
            )
            target_include_directories(trace-viewer-gui PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/gui"
            )
            target_link_libraries(trace-viewer-gui PRIVATE trace-viewer-core trace-viewer-imgui)
            target_compile_features(trace-viewer-gui PRIVATE cxx_std_17)
            set_target_properties(trace-viewer-gui PROPERTIES
                CXX_STANDARD 17
                CXX_STANDARD_REQUIRED ON
                CXX_EXTENSIONS OFF
            )
        else()
            message(STATUS "trace-viewer-gui: skipped (OpenGL not found)")
        endif()
    else()
        find_package(glfw3 QUIET)
        find_package(OpenGL QUIET)
        if(EXISTS "${_trace_imgui_dir}/imgui.cpp" AND EXISTS "${_trace_imnodes_dir}/imnodes.cpp" AND glfw3_FOUND AND OpenGL_FOUND)
            add_library(trace-viewer-imgui STATIC
                "${_trace_imgui_dir}/imgui.cpp"
                "${_trace_imgui_dir}/imgui_draw.cpp"
                "${_trace_imgui_dir}/imgui_tables.cpp"
                "${_trace_imgui_dir}/imgui_widgets.cpp"
                "${_trace_imgui_dir}/backends/imgui_impl_glfw.cpp"
                "${_trace_imgui_dir}/backends/imgui_impl_opengl3.cpp"
                "${_trace_imnodes_dir}/imnodes.cpp"
            )
            target_include_directories(trace-viewer-imgui PUBLIC "${_trace_imgui_dir}" "${_trace_imgui_dir}/backends" "${_trace_imnodes_dir}")
            target_link_libraries(trace-viewer-imgui PUBLIC glfw OpenGL::GL)
            add_executable(trace-viewer-gui src/gui/main.cpp src/gui/trace_viewer_app.cpp)
            target_link_libraries(trace-viewer-gui PRIVATE trace-viewer-core trace-viewer-imgui)
            target_compile_features(trace-viewer-gui PRIVATE cxx_std_17)
        else()
            message(STATUS "trace-viewer-gui: skipped (Dear ImGui, imnodes, or GLFW/OpenGL unavailable)")
        endif()
    endif()
endif()
