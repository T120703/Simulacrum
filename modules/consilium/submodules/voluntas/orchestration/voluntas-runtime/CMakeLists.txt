add_library(consilium-voluntas-runtime STATIC
    src/voluntas_engine.cpp
    include/consilium/voluntas/voluntas_engine.hpp
)
add_library(Simulacrum::Consilium::Voluntas::Runtime ALIAS consilium-voluntas-runtime)
add_library(Simulacrum::Consilium::Voluntas ALIAS consilium-voluntas-runtime)

target_include_directories(consilium-voluntas-runtime
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(consilium-voluntas-runtime
    PUBLIC Simulacrum::Consilium::Voluntas::Store
)
target_compile_features(consilium-voluntas-runtime PUBLIC cxx_std_17)
set_target_properties(consilium-voluntas-runtime PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_options(consilium-voluntas-runtime PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>
)

if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_voluntas_runtime_tests tests/test_voluntas_runtime.cpp)
    target_link_libraries(consilium_voluntas_runtime_tests
        PRIVATE Simulacrum::Consilium::Voluntas::Runtime
    )
    target_compile_features(consilium_voluntas_runtime_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_voluntas_runtime_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    )
    target_compile_options(consilium_voluntas_runtime_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>
    )
    add_test(NAME consilium_voluntas_runtime_tests COMMAND consilium_voluntas_runtime_tests)
endif()
