add_library(memoria-recall-scoring STATIC
    src/recall_compiler.cpp
    src/activation_scorer.cpp
    src/grounding_evaluator.cpp
    src/recall_frame_cache.cpp
    include/memoria/recall/recall_types.hpp
    include/memoria/recall/recall_compiler.hpp
    include/memoria/recall/activation_scorer.hpp
    include/memoria/recall/grounding_evaluator.hpp
    include/memoria/recall/recall_frame_cache.hpp
)
add_library(Simulacrum::Memoria::RecallScoring ALIAS memoria-recall-scoring)
target_include_directories(memoria-recall-scoring PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(memoria-recall-scoring PUBLIC Simulacrum::Memoria::CommonTypes)
target_compile_features(memoria-recall-scoring PUBLIC cxx_std_17)
set_target_properties(memoria-recall-scoring PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
)
target_compile_options(memoria-recall-scoring PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Wno-unused-parameter>
)

if(MEMORIA_BUILD_TESTS)
    add_executable(memoria_recall_scoring_tests tests/test_recall_scoring.cpp)
    target_link_libraries(memoria_recall_scoring_tests PRIVATE Simulacrum::Memoria::RecallScoring)
    target_compile_features(memoria_recall_scoring_tests PRIVATE cxx_std_17)
    target_compile_options(memoria_recall_scoring_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
    )
    add_test(NAME memoria_recall_scoring_tests COMMAND memoria_recall_scoring_tests)
endif()
