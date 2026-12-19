add_library(memoria-lexical-index STATIC
    src/lexical_index.cpp
    include/memoria/lexical_index/lexical_index.hpp
)
add_library(Simulacrum::Memoria::LexicalIndex ALIAS memoria-lexical-index)

target_include_directories(memoria-lexical-index
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(memoria-lexical-index
    PUBLIC
        Simulacrum::Memoria::CommonTypes
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(memoria-lexical-index PUBLIC cxx_std_17)
set_target_properties(memoria-lexical-index PROPERTIES
    CXX_STANDARD              17
    CXX_STANDARD_REQUIRED     ON
    CXX_EXTENSIONS            OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(memoria-lexical-index
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall -Wextra -Wpedantic -Wno-unused-parameter
        >
)

if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_lexical_index_tests tests/test_lexical_index.cpp)
    target_link_libraries(memoria_lexical_index_tests PRIVATE Simulacrum::Memoria::LexicalIndex)
    target_compile_features(memoria_lexical_index_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_lexical_index_tests
        PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
                -Wall -Wextra -Wpedantic -Wno-unused-parameter
            >
    )
    add_test(NAME memoria_lexical_index_tests COMMAND memoria_lexical_index_tests)
endif()
