add_library(consilium-intentio-types STATIC
    src/intent_definition.cpp
    include/consilium/intentio/types/intent_types.hpp
    include/consilium/intentio/types/intent_definition.hpp)
add_library(Simulacrum::Consilium::Intentio::Types ALIAS consilium-intentio-types)
target_include_directories(consilium-intentio-types PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-intentio-types PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(consilium-intentio-types PUBLIC cxx_std_17)
set_target_properties(consilium-intentio-types PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-intentio-types PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)

if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_intentio_types_tests tests/test_intentio_types.cpp)
    target_link_libraries(consilium_intentio_types_tests PRIVATE Simulacrum::Consilium::Intentio::Types)
    target_compile_features(consilium_intentio_types_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intentio_types_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_intentio_types_tests COMMAND consilium_intentio_types_tests)
    add_executable(consilium_intentio_paths_tests tests/test_paths.cpp)
    target_link_libraries(consilium_intentio_paths_tests PRIVATE Simulacrum::Consilium::Intentio::Types)
    target_compile_options(consilium_intentio_paths_tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_intentio_paths_tests COMMAND consilium_intentio_paths_tests)
endif()
