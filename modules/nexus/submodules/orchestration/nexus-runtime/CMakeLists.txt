cmake_minimum_required(VERSION 3.16)
project(nexus_runtime LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(nexus-runtime STATIC
    src/manifest.cpp
    src/nexus_hub.cpp
)
add_library(Simulacrum::NexusCore ALIAS nexus-runtime)

target_include_directories(nexus-runtime
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(nexus-runtime
    PUBLIC
        Simulacrum::NexusClock
        Simulacrum::NexusProtocol
        Simulacrum::NexusTransport
        Simulacrum::NexusMcp
        Threads::Threads
)

target_compile_features(nexus-runtime PUBLIC cxx_std_17)
set_target_properties(nexus-runtime PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(nexus-runtime PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)
