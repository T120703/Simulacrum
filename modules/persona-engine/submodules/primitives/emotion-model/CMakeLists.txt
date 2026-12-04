cmake_minimum_required(VERSION 3.16)

set(EMOTION_MODEL_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(EMOTION_MODEL_STANDALONE ON)
endif()

if(EMOTION_MODEL_STANDALONE)
    project(emotion-model LANGUAGES CXX)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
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

add_library(emotion-model STATIC
    src/plutchik_emotion_model.cpp
    src/null_emotion_model.cpp
    include/emotion-model/emotion_types.hpp
    include/emotion-model/plutchik_emotion_model.hpp
    include/emotion-model/null_emotion_model.hpp
    include/emotion-model/emotion_model.hpp
)
add_library(Simulacrum::EmotionModel ALIAS emotion-model)

target_include_directories(emotion-model
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(emotion-model PUBLIC nlohmann_json::nlohmann_json)

target_compile_features(emotion-model PUBLIC cxx_std_17)
set_target_properties(emotion-model PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(emotion-model PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

option(EMOTION_MODEL_BUILD_TESTS "Build emotion-model tests" ON)
if(EMOTION_MODEL_BUILD_TESTS)
    add_executable(emotion-model-tests tests/test_emotion_model.cpp)
    target_link_libraries(emotion-model-tests PRIVATE Simulacrum::EmotionModel)
    target_compile_options(emotion-model-tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME emotion_model_tests COMMAND emotion-model-tests)
endif()
