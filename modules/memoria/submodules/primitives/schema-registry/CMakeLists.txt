add_library(memoria-schema-registry STATIC
    src/schema_registry.cpp
    include/memoria/schema_registry/schema_registry.hpp
)
add_library(Simulacrum::Memoria::SchemaRegistry ALIAS memoria-schema-registry)
target_include_directories(memoria-schema-registry PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(memoria-schema-registry PUBLIC Simulacrum::Memoria::CommonTypes)
target_compile_features(memoria-schema-registry PUBLIC cxx_std_17)
set_target_properties(memoria-schema-registry PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
)
target_compile_options(memoria-schema-registry PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)
if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_schema_registry_tests tests/test_schema_registry.cpp)
    target_link_libraries(memoria_schema_registry_tests PRIVATE Simulacrum::Memoria::SchemaRegistry)
    target_compile_features(memoria_schema_registry_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_schema_registry_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME memoria_schema_registry_tests COMMAND memoria_schema_registry_tests)
endif()

# Preserve the built-in templates when no external schema_paths are configured.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS behavior.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/behavior.json" BEHAVIOR_JSON)
configure_file(src/behavior_schema.hpp.in behavior_schema.hpp @ONLY)
target_include_directories(memoria-schema-registry PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
