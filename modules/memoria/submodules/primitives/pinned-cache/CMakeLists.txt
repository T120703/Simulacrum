add_library(memoria-pinned-cache STATIC
    src/pinned_sector_cache.cpp
    include/memoria/pinned_cache/pinned_sector_cache.hpp
)
add_library(Simulacrum::Memoria::PinnedCache ALIAS memoria-pinned-cache)

target_include_directories(memoria-pinned-cache PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(memoria-pinned-cache
    PUBLIC Simulacrum::Memoria::CommonTypes Simulacrum::Memoria::SchemaRegistry
    PRIVATE Simulacrum::Memoria::LockedMemory
)
target_compile_features(memoria-pinned-cache PUBLIC cxx_std_17)
set_target_properties(memoria-pinned-cache PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_options(memoria-pinned-cache PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Wno-unused-parameter>
)

if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_pinned_cache_tests tests/test_pinned_cache.cpp)
    target_link_libraries(memoria_pinned_cache_tests PRIVATE Simulacrum::Memoria::PinnedCache)
    target_compile_features(memoria_pinned_cache_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_pinned_cache_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
    )
    add_test(NAME memoria_pinned_cache_tests COMMAND memoria_pinned_cache_tests)
endif()
