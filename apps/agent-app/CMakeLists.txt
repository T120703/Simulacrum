cmake_minimum_required(VERSION 3.16)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

add_library(agent-core STATIC
    # App config & logging
    src/app/debug_logger.cpp
    src/app/agent_config.cpp
    # LAM v2 Memory Read/Write Pipeline
    src/pipeline/intent_bridge.cpp
    src/pipeline/focus_manager.cpp
    src/pipeline/recall_orchestrator.cpp
    src/pipeline/context_assembler.cpp
    src/pipeline/turn_stream_store.cpp
    src/pipeline/format_a_parser.cpp
    src/pipeline/post_write_gatekeeper.cpp
    src/pipeline/consolidation_engine.cpp
)

target_include_directories(agent-core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(agent-core
    PUBLIC
        Simulacrum::Engine
        Simulacrum::Memory
        Simulacrum::IntentInjector
        Simulacrum::Persona
        Simulacrum::CognitiveCore
        nlohmann_json::nlohmann_json
    PRIVATE
        SQLite::SQLite3
)

target_compile_features(agent-core PUBLIC cxx_std_17)
set_target_properties(agent-core PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
)

target_compile_options(agent-core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

add_executable(agent-app
    src/app/chat_agent.cpp
    src/main.cpp
)

target_include_directories(agent-app
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(agent-app
    PRIVATE
        agent-core
        Simulacrum::Engine
        Simulacrum::ChatInterface
)

target_compile_features(agent-app PRIVATE cxx_std_17)
set_target_properties(agent-app PROPERTIES
    CXX_STANDARD          17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS        OFF
    BUILD_RPATH           "/usr/lib/aarch64-linux-gnu"
)

target_compile_options(agent-app PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(LAM_MONOLITHIC)
    target_link_options(agent-app PRIVATE -static)
endif()

option(AGENT_APP_BUILD_TESTS "Build agent-app unit tests" ON)
if(AGENT_APP_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage_a.cpp)
    add_executable(agent-stage-a-tests tests/test_stage_a.cpp)
    target_link_libraries(agent-stage-a-tests PRIVATE agent-core)
    add_test(NAME agent_stage_a_tests COMMAND agent-stage-a-tests)
endif()

if(AGENT_APP_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage_b.cpp)
    add_executable(agent-stage-b-tests tests/test_stage_b.cpp)
    target_link_libraries(agent-stage-b-tests PRIVATE agent-core)
    add_test(NAME agent_stage_b_tests COMMAND agent-stage-b-tests)
endif()