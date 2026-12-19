add_library(memoria-locked-memory STATIC src/locked_memory.cpp include/memoria/locked_memory/locked_buffer.hpp)
add_library(Simulacrum::Memoria::LockedMemory ALIAS memoria-locked-memory)
target_include_directories(memoria-locked-memory PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(memoria-locked-memory PUBLIC cxx_std_17)
set_target_properties(memoria-locked-memory PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(memoria-locked-memory PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
)
if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_locked_memory_tests tests/test_locked_memory.cpp)
    target_link_libraries(memoria_locked_memory_tests PRIVATE Simulacrum::Memoria::LockedMemory)
    target_compile_options(memoria_locked_memory_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
    )
    add_test(NAME memoria_locked_memory_tests COMMAND memoria_locked_memory_tests)
endif()
