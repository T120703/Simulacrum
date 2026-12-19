find_package(Threads REQUIRED)
add_library(consilium-voluntas-store STATIC
    src/agenda_store.cpp
    src/agenda_json.cpp
    include/consilium/voluntas/agenda_store.hpp
    include/consilium/voluntas/agenda_json.hpp
)
add_library(Simulacrum::Consilium::Voluntas::Store ALIAS consilium-voluntas-store)
target_include_directories(consilium-voluntas-store
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(consilium-voluntas-store
    PUBLIC Simulacrum::Consilium::Voluntas::Types
    PRIVATE Threads::Threads SQLite::SQLite3 nlohmann_json::nlohmann_json
)
target_compile_features(consilium-voluntas-store PUBLIC cxx_std_17)
set_target_properties(consilium-voluntas-store PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_options(consilium-voluntas-store PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_voluntas_store_tests tests/test_agenda_store.cpp)
    target_link_libraries(consilium_voluntas_store_tests PRIVATE Simulacrum::Consilium::Voluntas::Store SQLite::SQLite3)
    target_compile_features(consilium_voluntas_store_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_voluntas_store_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_voluntas_store_tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_voluntas_store_tests COMMAND consilium_voluntas_store_tests)
endif()
