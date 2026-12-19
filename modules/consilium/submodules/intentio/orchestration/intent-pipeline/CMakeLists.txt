add_library(consilium-intentio-pipeline STATIC
    src/intent_pipeline.cpp
    include/consilium/intentio/pipeline/intent_pipeline.hpp)
add_library(Simulacrum::Consilium::Intentio::Pipeline ALIAS consilium-intentio-pipeline)
target_include_directories(consilium-intentio-pipeline PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-intentio-pipeline
    PUBLIC Simulacrum::Consilium::Intentio::Recognizer Simulacrum::Consilium::Intentio::Emitter
    PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(consilium-intentio-pipeline PUBLIC cxx_std_17)
set_target_properties(consilium-intentio-pipeline PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-intentio-pipeline PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_intentio_pipeline_tests tests/test_intent_pipeline.cpp)
    target_link_libraries(consilium_intentio_pipeline_tests PRIVATE Simulacrum::Consilium::Intentio::Pipeline)
    target_compile_features(consilium_intentio_pipeline_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intentio_pipeline_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_intentio_pipeline_tests COMMAND consilium_intentio_pipeline_tests)
endif()
