set(MEMORIA_ENGINE_SOURCES
    src/memoria_config.cpp
    src/coordinator_db.cpp
    src/shard_manager.cpp
    src/search_index_coordinator.cpp
)
# Phase 3B will add src/memoria_store.cpp when it exists.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/memoria_store.cpp")
    list(APPEND MEMORIA_ENGINE_SOURCES src/memoria_store.cpp)
endif()

add_library(memoria-engine STATIC
    ${MEMORIA_ENGINE_SOURCES}
    include/memoria/engine/memoria_config.hpp
    include/memoria/engine/memoria_types.hpp
    include/memoria/engine/memoria_store.hpp
)
add_library(Simulacrum::Memoria::Engine ALIAS memoria-engine)

target_include_directories(memoria-engine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(memoria-engine
    PUBLIC
        Simulacrum::Memoria::CommonTypes
        Simulacrum::Memoria::SchemaRegistry
        Simulacrum::Memoria::EmbeddingContract
        Simulacrum::Memoria::PinnedCache
        Simulacrum::Memoria::RecallScoring
        Simulacrum::Memoria::VectorIndex
        Simulacrum::Memoria::HcsrGraph
    PRIVATE
        Simulacrum::Memoria::LockedMemory
        Simulacrum::Memoria::LexicalIndex
        SQLite::SQLite3
        nlohmann_json::nlohmann_json
)
target_compile_features(memoria-engine PUBLIC cxx_std_17)
set_target_properties(memoria-engine PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_options(memoria-engine PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_storage_coordinators_tests tests/test_storage_coordinators.cpp)
    target_include_directories(memoria_storage_coordinators_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(memoria_storage_coordinators_tests PRIVATE
        Simulacrum::Memoria::Engine
        Simulacrum::Memoria::LexicalIndex
        Simulacrum::Memoria::HcsrGraph
        SQLite::SQLite3
    )
    target_compile_features(memoria_storage_coordinators_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_storage_coordinators_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
    )
    add_test(NAME memoria_storage_coordinators_tests COMMAND memoria_storage_coordinators_tests)

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_memoria_engine_e2e.cpp")
        add_executable(memoria_engine_e2e_tests tests/test_memoria_engine_e2e.cpp)
        target_link_libraries(memoria_engine_e2e_tests PRIVATE Simulacrum::Memoria::Engine)
        target_compile_features(memoria_engine_e2e_tests PRIVATE cxx_std_17)
        target_compile_options(memoria_engine_e2e_tests PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
        )
        add_test(NAME memoria_engine_e2e_tests COMMAND memoria_engine_e2e_tests)
    endif()
endif()
