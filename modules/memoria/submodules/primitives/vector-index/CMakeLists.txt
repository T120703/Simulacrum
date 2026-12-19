find_package(Threads REQUIRED)

add_library(memoria-vector-index STATIC
    src/vector_table.cpp
    src/sqlite_vec_backend.cpp
    src/ephemeral_vec_backend.cpp
    src/vector_store.cpp
    src/vector_store_manager.cpp
    include/memoria/vector_index/vector_types.hpp
    include/memoria/vector_index/vector_store.hpp
    include/memoria/vector_index/vector_store_manager.hpp
)
add_library(Simulacrum::Memoria::VectorIndex ALIAS memoria-vector-index)
target_include_directories(memoria-vector-index
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(memoria-vector-index
    PUBLIC Simulacrum::Memoria::CommonTypes
    PRIVATE Simulacrum::Memoria::LockedMemory SQLite::SQLite3 Threads::Threads
)
target_compile_features(memoria-vector-index PUBLIC cxx_std_17)
set_target_properties(memoria-vector-index PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(memoria-vector-index PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter)
endif()

if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_vector_index_tests tests/test_vector_index.cpp)
    target_include_directories(memoria_vector_index_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(memoria_vector_index_tests PRIVATE
        Simulacrum::Memoria::VectorIndex SQLite::SQLite3 Threads::Threads
    )
    target_compile_features(memoria_vector_index_tests PRIVATE cxx_std_17)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(memoria_vector_index_tests PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter)
    endif()
    add_test(NAME memoria_vector_index_tests COMMAND memoria_vector_index_tests)
endif()
