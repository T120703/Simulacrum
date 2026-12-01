cmake_minimum_required(VERSION 3.16)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

# Library internal agent-core (Tahap A: Read Path, Debug Logger, Context, TurnStream)
add_library(agent-core STATIC
    src/debug_logger.cpp
    src/agent_config.cpp
    src/intent_bridge.cpp
    src/focus_manager.cpp
    src/recall_orchestrator.cpp
    src/context_assembler.cpp
    src/turn_stream_store.cpp
    # Tahap B
    src/format_a_parser.cpp
    src/post_write_gatekeeper.cpp
    src/consolidation_engine.cpp
    # Persona & Plutchik Emotion (Tahap 1)
    src/plutchik_emotion.cpp
    src/persona_store.cpp
    # Persona Trigger, External Feedback, & Greeting (Tahap 2)
    src/persona_trigger_matcher.cpp
    src/external_feedback_analyzer.cpp
    src/greeting_manager.cpp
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

# Executable utama (akan dihubungkan penuh ke agent-core pada Tahap C)
add_executable(agent-app
    src/chat_agent.cpp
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
    # SQLite dari Miniforge menyisipkan /home/edelweiss/miniforge3/lib ke RUNPATH.
    # Tanpa entri sistem lebih dulu, loader memakai ncursesw 6.6 Miniforge padahal
    # target ini dibangun melawan header ncursesw 6.5 sistem -> crash di newterm().
    BUILD_RPATH           "/usr/lib/aarch64-linux-gnu"
)

target_compile_options(agent-app PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

if(LAM_MONOLITHIC)
    target_link_options(agent-app PRIVATE -static)
endif()

# Unit tests Tahap A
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

if(AGENT_APP_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persona_stage1.cpp)
    add_executable(agent-persona-stage1-tests tests/test_persona_stage1.cpp)
    target_link_libraries(agent-persona-stage1-tests PRIVATE agent-core SQLite::SQLite3)
    add_test(NAME agent_persona_stage1_tests COMMAND agent-persona-stage1-tests)
endif()

if(AGENT_APP_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persona_stage2.cpp)
    add_executable(agent-persona-stage2-tests tests/test_persona_stage2.cpp)
    target_link_libraries(agent-persona-stage2-tests PRIVATE agent-core SQLite::SQLite3)
    add_test(NAME agent_persona_stage2_tests COMMAND agent-persona-stage2-tests)
endif()
