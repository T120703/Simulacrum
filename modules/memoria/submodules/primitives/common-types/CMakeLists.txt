add_library(memoria-common-types INTERFACE)
add_library(Simulacrum::Memoria::CommonTypes ALIAS memoria-common-types)
target_include_directories(memoria-common-types INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(memoria-common-types INTERFACE nlohmann_json::nlohmann_json)
target_compile_features(memoria-common-types INTERFACE cxx_std_17)

if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_common_types_tests tests/test_common_types.cpp)
    target_link_libraries(memoria_common_types_tests PRIVATE Simulacrum::Memoria::CommonTypes)
    target_include_directories(memoria_common_types_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../locked-memory/include"
    )
    target_compile_options(memoria_common_types_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
    )
    add_test(NAME memoria_common_types_tests COMMAND memoria_common_types_tests)
endif()
