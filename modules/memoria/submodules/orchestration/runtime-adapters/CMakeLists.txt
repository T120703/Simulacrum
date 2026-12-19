add_library(memoria-machina-adapter STATIC
    src/machina_embedding_adapter.cpp
    include/memoria/runtime/machina_embedding_adapter.hpp
)
add_library(Simulacrum::Memoria::MachinaAdapter ALIAS memoria-machina-adapter)

target_include_directories(memoria-machina-adapter
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(memoria-machina-adapter
    PUBLIC
        Simulacrum::Memoria::EmbeddingContract
    PRIVATE
        Simulacrum::Machina
)

target_compile_features(memoria-machina-adapter PUBLIC cxx_std_17)
set_target_properties(memoria-machina-adapter PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(memoria-machina-adapter
    PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
            -Wall -Wextra -Wpedantic -Wno-unused-parameter
        >
)
