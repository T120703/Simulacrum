add_library(consilium-machina-adapter STATIC
    src/machina_embedding_adapter.cpp
    include/consilium/runtime/machina_embedding_adapter.hpp
)
add_library(Simulacrum::Consilium::MachinaAdapter ALIAS consilium-machina-adapter)
target_include_directories(consilium-machina-adapter PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-machina-adapter PUBLIC
    Simulacrum::Consilium::Intentio::Recognizer
    Simulacrum::Machina)
target_compile_features(consilium-machina-adapter PUBLIC cxx_std_17)
set_target_properties(consilium-machina-adapter PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-machina-adapter PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)

if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_machina_adapter_lifecycle_tests
        tests/test_machina_adapter_lifecycle.cpp)
    target_link_libraries(consilium_machina_adapter_lifecycle_tests PRIVATE
        Simulacrum::Consilium::MachinaAdapter)
    target_compile_features(consilium_machina_adapter_lifecycle_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_machina_adapter_lifecycle_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-mismatched-new-delete>)
    add_test(NAME consilium_machina_adapter_lifecycle_tests
        COMMAND consilium_machina_adapter_lifecycle_tests)
    add_test(NAME consilium_machina_adapter_probe_callback_tests
        COMMAND consilium_machina_adapter_lifecycle_tests --probe-callback)
    set_tests_properties(consilium_machina_adapter_probe_callback_tests PROPERTIES
        TIMEOUT 15 SKIP_RETURN_CODE 77)
    add_test(NAME consilium_machina_adapter_generation_callback_tests
        COMMAND consilium_machina_adapter_lifecycle_tests --generation-callback)
    set_tests_properties(consilium_machina_adapter_generation_callback_tests PROPERTIES
        TIMEOUT 15 SKIP_RETURN_CODE 77)
endif()
