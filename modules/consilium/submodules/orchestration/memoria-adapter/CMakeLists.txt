if(NOT TARGET Simulacrum::Consilium::Intentio::Recognizer OR NOT TARGET Simulacrum::MemoriaCore)
    message(FATAL_ERROR "Memoria intent adapter requires Intentio Recognizer and MemoriaCore")
endif()
add_library(consilium-memoria-adapter STATIC
    src/memoria_intent_retriever.cpp
    include/consilium/runtime/memoria_intent_retriever.hpp)
add_library(Simulacrum::Consilium::MemoriaAdapter ALIAS consilium-memoria-adapter)
target_include_directories(consilium-memoria-adapter PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-memoria-adapter PUBLIC
    Simulacrum::Consilium::Intentio::Recognizer
    Simulacrum::MemoriaCore)
target_compile_features(consilium-memoria-adapter PUBLIC cxx_std_17)
set_target_properties(consilium-memoria-adapter PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-memoria-adapter PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_memoria_adapter_tests tests/test_memoria_intent_retriever.cpp)
    target_link_libraries(consilium_memoria_adapter_tests PRIVATE Simulacrum::Consilium::MemoriaAdapter Simulacrum::Consilium::Intentio::Pipeline)
    target_compile_features(consilium_memoria_adapter_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_memoria_adapter_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_memoria_adapter_tests COMMAND consilium_memoria_adapter_tests)
endif()
