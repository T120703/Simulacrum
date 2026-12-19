cmake_minimum_required(VERSION 3.16)
project(SimulacrumCognitiveRuntime LANGUAGES CXX)

add_library(cognitive-runtime STATIC
    src/difficulty_adapter.cpp
    src/decision_adapter.cpp
    src/goal_planner.cpp
    src/experience_processor.cpp
    src/cognitive_core.cpp
)
add_library(Simulacrum::Cognitive::Runtime ALIAS cognitive-runtime)

target_include_directories(cognitive-runtime
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(cognitive-runtime
    PUBLIC
        Simulacrum::Cognitive::ToolRegistry
        Simulacrum::Cognitive::AgentRegistry
        Simulacrum::Cognitive::ActionProtocols
        Simulacrum::Cognitive::DifficultyEstimator
        Simulacrum::Cognitive::DecisionPolicy
        Simulacrum::Cognitive::Store
        Simulacrum::Cognitive::MemoryActivation
)

target_compile_features(cognitive-runtime PUBLIC cxx_std_17)
set_target_properties(cognitive-runtime PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(cognitive-runtime PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)
