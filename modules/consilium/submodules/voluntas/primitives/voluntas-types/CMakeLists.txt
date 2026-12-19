add_library(consilium-voluntas-types INTERFACE)
add_library(Simulacrum::Consilium::Voluntas::Types ALIAS consilium-voluntas-types)
target_include_directories(consilium-voluntas-types INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(consilium-voluntas-types INTERFACE cxx_std_17)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_voluntas_types_tests tests/test_voluntas_types.cpp)
    target_link_libraries(consilium_voluntas_types_tests PRIVATE Simulacrum::Consilium::Voluntas::Types)
    target_compile_features(consilium_voluntas_types_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_voluntas_types_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    )
    target_compile_options(consilium_voluntas_types_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
    )
    add_test(NAME consilium_voluntas_types_tests COMMAND consilium_voluntas_types_tests)
endif()
