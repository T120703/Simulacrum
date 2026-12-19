cmake_minimum_required(VERSION 3.16)
project(machina_only_embedding LANGUAGES C CXX)

get_filename_component(SIMULACRUM_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../../.." ABSOLUTE)

set(MEMORY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MEMORIA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MEMORIA_BUILD_EMBEDDING_ADAPTERS ON CACHE BOOL "" FORCE)
set(MACHINA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MACHINA_ENABLE_LLAMA_CPP OFF CACHE BOOL "" FORCE)
set(MACHINA_ENABLE_OPEN_RKNPU2 OFF CACHE BOOL "" FORCE)
set(MACHINA_ENABLE_SHERPA_ONNX OFF CACHE BOOL "" FORCE)

if(TARGET Simulacrum::Engine OR TARGET runtime-engine)
    message(FATAL_ERROR "Test harness must start without runtime-engine")
endif()

add_subdirectory("${SIMULACRUM_ROOT}/legacy/modules/memory" memory)
add_subdirectory("${SIMULACRUM_ROOT}/modules/memoria" memoria)

if(TARGET Simulacrum::Engine OR TARGET runtime-engine)
    message(FATAL_ERROR "Memory/Memoria introduced a runtime-engine target dependency")
endif()

foreach(target IN ITEMS memory memoria memoria-machina-adapter)
    if(TARGET "${target}")
        get_target_property(links "${target}" LINK_LIBRARIES)
        if(links MATCHES "runtime-engine|Simulacrum::Engine")
            message(FATAL_ERROR "${target} links runtime-engine: ${links}")
        endif()
    endif()
endforeach()
