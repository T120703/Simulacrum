cmake_minimum_required(VERSION 3.16)
project(SimulacrumPersona LANGUAGES CXX)

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json REQUIRED)
endif()
add_library(persona src/persona.cpp src/registry.cpp src/profile.cpp)
target_link_libraries(persona PRIVATE nlohmann_json::nlohmann_json)
target_compile_definitions(persona PRIVATE
    PERSONA_CONFIG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../config/persona"
    PERSONA_DEFAULT_REGISTRY="${CMAKE_CURRENT_SOURCE_DIR}/../../config/persona/emotions.json")
add_library(Simulacrum::Persona ALIAS persona)
target_compile_features(persona PUBLIC cxx_std_17)
target_include_directories(persona PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

option(PERSONA_BUILD_TESTS "Build Persona tests" ON)
if(PERSONA_BUILD_TESTS)
    enable_testing()
    add_executable(persona-tests tests/test_persona.cpp)
    target_compile_definitions(persona-tests PRIVATE TIMELINE_REGISTRY="${CMAKE_CURRENT_SOURCE_DIR}/tests/timeline.json")
    target_link_libraries(persona-tests PRIVATE Simulacrum::Persona)
    add_test(NAME persona-tests COMMAND persona-tests)
    add_executable(persona-registry-tests tests/test_registry.cpp)
    target_link_libraries(persona-registry-tests PRIVATE Simulacrum::Persona)
    add_test(NAME persona-registry-tests COMMAND persona-registry-tests)
    add_executable(persona-profile-tests tests/test_profile.cpp)
    target_compile_definitions(persona-profile-tests PRIVATE PROFILE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../config/persona/profiles")
    target_link_libraries(persona-profile-tests PRIVATE Simulacrum::Persona)
    add_test(NAME persona-profile-tests COMMAND persona-profile-tests)
endif()
