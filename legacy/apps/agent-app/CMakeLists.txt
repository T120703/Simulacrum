cmake_minimum_required(VERSION 3.16)

if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 REQUIRED)
endif()

add_library(agent-core STATIC
    # App config & logging
    src/app/chat_agent.cpp
    src/app/debug_logger.cpp
    src/app/agent_config.cpp
    # LAM v2 Memory Read/Write Pipeline
    src/pipeline/intent_bridge.cpp
    src/pipeline/tool_arg_resolver.cpp
    src/pipeline/work_reference.cpp
    src/pipeline/focus_manager.cpp
    src/pipeline/recall_orchestrator.cpp
    src/pipeline/context_assembler.cpp
    src/pipeline/turn_stream_store.cpp
    src/pipeline/format_a_parser.cpp
    src/pipeline/post_write_gatekeeper.cpp
    src/pipeline/consolidation_engine.cpp
    src/pipeline/memory_activation_bridge.cpp
    src/pipeline/nexus_bridge.cpp
)

target_include_directories(agent-core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(agent-core
    PUBLIC
        Simulacrum::Engine
        Simulacrum::ChatInterface
        Simulacrum::Memory
        Simulacrum::IntentEngine
        Simulacrum::PersonaEngine
        Simulacrum::CognitiveEngine
        Simulacrum::Nexus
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
    target_link_libraries(agent-stage-a-tests PRIVATE agent-core SQLite::SQLite3)
    add_test(NAME agent_stage_a_tests COMMAND agent-stage-a-tests)
    set_tests_properties(agent_stage_a_tests PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

if(AGENT_APP_BUILD_TESTS)
    add_executable(agent-cognitive-e2e-test tests/test_cognitive_e2e.cpp)
    target_link_libraries(agent-cognitive-e2e-test PRIVATE agent-core)
    add_test(NAME agent_cognitive_e2e COMMAND agent-cognitive-e2e-test)
    set_tests_properties(agent_cognitive_e2e PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

if(AGENT_APP_BUILD_TESTS)
    add_executable(agent-nexus-tests tests/test_nexus_integration.cpp)
    target_link_libraries(agent-nexus-tests PRIVATE agent-core)
    add_test(NAME agent_nexus_tests COMMAND agent-nexus-tests)
    set_tests_properties(agent_nexus_tests PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

if(AGENT_APP_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage_b.cpp)
    add_executable(agent-stage-b-tests tests/test_stage_b.cpp)
    target_link_libraries(agent-stage-b-tests PRIVATE agent-core)
    add_test(NAME agent_stage_b_tests COMMAND agent-stage-b-tests)
endif()
if(AGENT_APP_BUILD_TESTS)
    add_executable(agent-fast-reply-test tests/test_fast_reply.cpp)
    target_link_libraries(agent-fast-reply-test PRIVATE agent-core)
    add_test(NAME agent_fast_reply COMMAND agent-fast-reply-test "${CMAKE_SOURCE_DIR}/config")
    add_test(NAME agent_work_context COMMAND agent-fast-reply-test "${CMAKE_SOURCE_DIR}/config" work-context)
    add_test(NAME agent_fast_reply_worker_active COMMAND agent-fast-reply-test "${CMAKE_SOURCE_DIR}/config" worker-active)
    set_tests_properties(agent_fast_reply agent_fast_reply_worker_active agent_work_context PROPERTIES SKIP_RETURN_CODE 77 LABELS "local-model")

    add_executable(agent-retrieval-benchmark tests/test_retrieval_benchmark.cpp)
    target_link_libraries(agent-retrieval-benchmark PRIVATE agent-core)
    add_test(NAME agent_retrieval_benchmark_mock COMMAND agent-retrieval-benchmark mock)
    add_test(NAME agent_retrieval_benchmark_real COMMAND agent-retrieval-benchmark "${CMAKE_SOURCE_DIR}/config")
    set_tests_properties(agent_retrieval_benchmark_real PROPERTIES SKIP_RETURN_CODE 77 LABELS "local-model")

    add_executable(agent-retrieval-calibration tests/test_retrieval_calibration.cpp)
    target_link_libraries(agent-retrieval-calibration PRIVATE agent-core)
    add_test(NAME agent_retrieval_calibration_mock COMMAND agent-retrieval-calibration mock)
    add_test(NAME agent_retrieval_calibration_real COMMAND agent-retrieval-calibration "${CMAKE_SOURCE_DIR}/config")
    set_tests_properties(agent_retrieval_calibration_real PROPERTIES SKIP_RETURN_CODE 77 LABELS "local-model")
endif()
