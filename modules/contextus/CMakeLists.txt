cmake_minimum_required(VERSION 3.16)
project(SimulacrumContextus LANGUAGES CXX)

add_library(contextus src/contextus.cpp)
add_library(Simulacrum::Contextus ALIAS contextus)
target_include_directories(contextus PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../memoria/submodules/primitives/common-types/include)
target_include_directories(contextus PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(contextus PUBLIC cxx_std_17)

option(CONTEXTUS_BUILD_TESTS "Build Contextus tests" ON)
if(CONTEXTUS_BUILD_TESTS)
    enable_testing()
    add_executable(contextus-tests tests/test_contextus.cpp)
    target_link_libraries(contextus-tests PRIVATE Simulacrum::Contextus)
    add_test(NAME contextus-tests COMMAND contextus-tests)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_language(C)
    set(MEMORIA_BUILD_TESTS OFF)
    set(MEMORIA_BUILD_EMBEDDING_ADAPTERS OFF)
    set(CONSILIUM_BUILD_TESTS OFF)
    set(CONSILIUM_ENABLE_VOLUNTAS OFF)
    set(CONSILIUM_BUILD_MEMORIA_ADAPTER ON)
    add_subdirectory(../memoria memoria EXCLUDE_FROM_ALL)
    add_subdirectory(../consilium consilium EXCLUDE_FROM_ALL)
endif()

if(TARGET Simulacrum::Consilium::MemoriaAdapter)
    add_library(contextus-runtime src/runtime.cpp src/discretio.cpp)
    add_library(Simulacrum::ContextusRuntime ALIAS contextus-runtime)
    target_link_libraries(contextus-runtime PUBLIC Simulacrum::Contextus
        Simulacrum::Consilium::MemoriaAdapter)
    if(CONTEXTUS_BUILD_TESTS)
        add_executable(contextus-runtime-tests tests/test_runtime.cpp)
        target_link_libraries(contextus-runtime-tests PRIVATE Simulacrum::ContextusRuntime)
        add_test(NAME contextus-runtime-tests COMMAND contextus-runtime-tests)
    endif()
endif()

if(CONTEXTUS_BUILD_TESTS AND TARGET contextus-runtime AND MACHINA_ENABLE_LLAMA_CPP
   AND TARGET Simulacrum::Memoria::MachinaAdapter)
    add_executable(contextus-live-tests tests/test_live.cpp)
    target_link_libraries(contextus-live-tests PRIVATE Simulacrum::ContextusRuntime
        Simulacrum::Memoria::MachinaAdapter Simulacrum::Machina)
    add_test(NAME contextus-live-tests COMMAND contextus-live-tests)
    set_tests_properties(contextus-live-tests PROPERTIES SKIP_RETURN_CODE 77)
endif()

if(TARGET contextus-live-tests)
    add_executable(contextus-native-intent EXCLUDE_FROM_ALL tests/native_intent.cpp)
    target_link_libraries(contextus-native-intent PRIVATE Simulacrum::ContextusRuntime
        Simulacrum::Memoria::MachinaAdapter Simulacrum::Machina)
    add_executable(contextus-intent-benchmark EXCLUDE_FROM_ALL tests/benchmark_intent.cpp)
    target_link_libraries(contextus-intent-benchmark PRIVATE Simulacrum::ContextusRuntime
        Simulacrum::Memoria::MachinaAdapter Simulacrum::Machina)

    add_executable(contextus-discretio-tests tests/test_discretio.cpp)
    target_link_libraries(contextus-discretio-tests PRIVATE Simulacrum::ContextusRuntime
        Simulacrum::Memoria::MachinaAdapter)
    add_test(NAME contextus-discretio-tests COMMAND contextus-discretio-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/models/discretio.json")
    set_tests_properties(contextus-discretio-tests PROPERTIES SKIP_RETURN_CODE 77)
endif()
