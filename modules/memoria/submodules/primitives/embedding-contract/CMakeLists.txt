add_library(memoria-embedding-contract STATIC
    src/embedding_prompt.cpp
    src/fingerprint_guard.cpp
    include/memoria/embedding/embedding_prompt.hpp
    include/memoria/embedding/embedding_adapter.hpp
    include/memoria/embedding/reranker_adapter.hpp
    include/memoria/embedding/fingerprint_guard.hpp
)
add_library(Simulacrum::Memoria::EmbeddingContract ALIAS memoria-embedding-contract)
target_include_directories(memoria-embedding-contract PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(memoria-embedding-contract PUBLIC Simulacrum::Memoria::CommonTypes)
target_compile_features(memoria-embedding-contract PUBLIC cxx_std_17)
set_target_properties(memoria-embedding-contract PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(memoria-embedding-contract PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>)
if(MEMORIA_BUILD_TESTS)
 add_executable(memoria_embedding_contract_tests tests/test_embedding_contract.cpp)
 target_link_libraries(memoria_embedding_contract_tests PRIVATE Simulacrum::Memoria::EmbeddingContract)
 target_compile_features(memoria_embedding_contract_tests PRIVATE cxx_std_17)
 target_compile_options(memoria_embedding_contract_tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>)
 add_test(NAME memoria_embedding_contract_tests COMMAND memoria_embedding_contract_tests)
endif()
