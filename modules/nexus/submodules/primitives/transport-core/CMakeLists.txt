cmake_minimum_required(VERSION 3.16)
project(nexus_transport_core LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(nexus-transport STATIC
    src/in_process_transport.cpp
    src/stdio_transport.cpp
    src/subprocess_transport.cpp
    src/unix_socket_transport.cpp
)
add_library(Simulacrum::NexusTransport ALIAS nexus-transport)

target_include_directories(nexus-transport
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(nexus-transport PUBLIC Simulacrum::NexusProtocol Threads::Threads)
target_compile_features(nexus-transport PUBLIC cxx_std_17)
set_target_properties(nexus-transport PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_compile_options(nexus-transport PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
)

if(NEXUS_BUILD_TESTS)
    add_executable(nexus-transport-tests tests/test_transport_core.cpp)
    target_link_libraries(nexus-transport-tests PRIVATE Simulacrum::NexusTransport)
    target_compile_features(nexus-transport-tests PRIVATE cxx_std_17)
    foreach(case IN ITEMS in-process subprocess-ndjson subprocess-binary subprocess-lifecycle unix-clients)
        add_test(NAME nexus_transport_${case} COMMAND nexus-transport-tests ${case})
    endforeach()
endif()
