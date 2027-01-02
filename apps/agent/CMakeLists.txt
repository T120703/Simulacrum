add_executable(simulacrum-agent main.cpp)
target_link_libraries(simulacrum-agent PRIVATE Simulacrum::Machina
    Simulacrum::Contextus Simulacrum::ChatInterface)

add_executable(agent-history-tests test_history.cpp)
target_link_libraries(agent-history-tests PRIVATE Simulacrum::Machina Simulacrum::Contextus)
add_test(NAME agent-history COMMAND agent-history-tests)

if(MACHINA_ENABLE_OPEN_RKNPU2)
    add_executable(agent-m0-probe EXCLUDE_FROM_ALL m0/probe.cpp)
    target_link_libraries(agent-m0-probe PRIVATE Simulacrum::Machina nlohmann_json::nlohmann_json)
endif()

if(TARGET Simulacrum::ContextusRuntime AND TARGET Simulacrum::Consilium)
    add_executable(agent-m0-configs EXCLUDE_FROM_ALL m0/configs.cpp)
    target_link_libraries(agent-m0-configs PRIVATE Simulacrum::Machina
        Simulacrum::ContextusRuntime Simulacrum::Consilium)
endif()

add_library(agent-conversation STATIC agent_roles.cpp utterance.cpp memory_retriever.cpp note_store.cpp web_browser.cpp orchestrator.cpp conversation.cpp thinking.cpp routing.cpp memory_pipeline.cpp)
target_include_directories(agent-conversation PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/orchestration/consilium-coordinator/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/behavior")
target_link_libraries(agent-conversation PUBLIC Simulacrum::Consilium
    Simulacrum::Consilium::Behavior Simulacrum::Contextus Simulacrum::Machina PRIVATE sqlite3-static)
if(TARGET Simulacrum::Memoria::MachinaAdapter)
    target_link_libraries(agent-conversation PRIVATE Simulacrum::Memoria::MachinaAdapter)
    target_compile_definitions(agent-conversation PRIVATE SIMULACRUM_HAS_MEMORIA_EMBEDDING=1)
endif()
if(TARGET Simulacrum::Consilium::MachinaAdapter)
    target_link_libraries(agent-conversation PRIVATE Simulacrum::Consilium::MachinaAdapter)
    target_compile_definitions(agent-conversation PRIVATE SIMULACRUM_HAS_CONSILIUM_EMBEDDING=1)
endif()
find_package(CURL QUIET)
if(CURL_FOUND)
    target_link_libraries(agent-conversation PRIVATE CURL::libcurl)
    target_compile_definitions(agent-conversation PRIVATE SIMULACRUM_HAS_CURL=1)
endif()
target_link_libraries(simulacrum-agent PRIVATE agent-conversation)
add_executable(agent-conversation-tests test_conversation.cpp)
target_link_libraries(agent-conversation-tests PRIVATE agent-conversation)
add_test(NAME agent-conversation COMMAND agent-conversation-tests)
set_tests_properties(agent-conversation PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

if(MACHINA_ENABLE_OPENAI_API)
    find_program(AGENT_PYTHON_EXECUTABLE python3)
    if(AGENT_PYTHON_EXECUTABLE)
        add_test(NAME agent-cli-failure COMMAND "${AGENT_PYTHON_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_cli_failure.py" $<TARGET_FILE:simulacrum-agent>)
        set_tests_properties(agent-cli-failure PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15)
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(AGENT_SCRIPT_EXECUTABLE script)
    if(AGENT_SCRIPT_EXECUTABLE)
        add_executable(agent-delivery-tests test_delivery.cpp)
        target_link_libraries(agent-delivery-tests PRIVATE Simulacrum::ChatInterface)
        foreach(mode full partial)
            add_test(NAME agent-delivery-${mode} COMMAND ${AGENT_SCRIPT_EXECUTABLE}
                -qec "stty rows 40 cols 140 && '$<TARGET_FILE:agent-delivery-tests>' ${mode}" /dev/null)
            set_tests_properties(agent-delivery-${mode} PROPERTIES ENVIRONMENT "TERM=xterm" TIMEOUT 10)
        endforeach()
        add_executable(agent-chat-ui-tests test_chat_ui.cpp)
        target_link_libraries(agent-chat-ui-tests PRIVATE agent-conversation Simulacrum::ChatInterface)
        add_test(NAME agent-chat-ui COMMAND ${AGENT_SCRIPT_EXECUTABLE}
            -qec "stty rows 40 cols 140 && '$<TARGET_FILE:agent-chat-ui-tests>'" /dev/null)
        set_tests_properties(agent-chat-ui PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            ENVIRONMENT "TERM=xterm" TIMEOUT 15)
    endif()
endif()

add_executable(agent-thinking-tests test_thinking.cpp)
target_link_libraries(agent-thinking-tests PRIVATE agent-conversation)
add_test(NAME agent-thinking COMMAND agent-thinking-tests)
set_tests_properties(agent-thinking PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20)

add_executable(agent-temporal-tests test_temporal.cpp)
target_link_libraries(agent-temporal-tests PRIVATE agent-conversation)
add_test(NAME agent-temporal COMMAND agent-temporal-tests)
set_tests_properties(agent-temporal PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 45)

add_executable(agent-routing-tests test_routing.cpp)
target_link_libraries(agent-routing-tests PRIVATE agent-conversation)
add_test(NAME agent-routing COMMAND agent-routing-tests)
set_tests_properties(agent-routing PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20)

add_executable(agent-spontaneous-tests test_spontaneous.cpp)
target_include_directories(agent-spontaneous-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/behavior")
target_link_libraries(agent-spontaneous-tests PRIVATE agent-conversation)
add_test(NAME agent-spontaneous COMMAND agent-spontaneous-tests)
set_tests_properties(agent-spontaneous PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-drive-tests test_drives.cpp)
target_include_directories(agent-drive-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/behavior")
target_link_libraries(agent-drive-tests PRIVATE agent-conversation)
add_test(NAME agent-drives COMMAND agent-drive-tests)
set_tests_properties(agent-drives PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20)

add_executable(agent-object-tests test_objects.cpp)
target_include_directories(agent-object-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/behavior")
target_link_libraries(agent-object-tests PRIVATE agent-conversation)
add_test(NAME agent-objects COMMAND agent-object-tests)
set_tests_properties(agent-objects PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-m8-tests test_m8.cpp)
target_include_directories(agent-m8-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/orchestration/consilium-coordinator/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/behavior")
target_link_libraries(agent-m8-tests PRIVATE agent-conversation)
add_test(NAME agent-m8 COMMAND agent-m8-tests)
set_tests_properties(agent-m8 PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 30)

# These scenarios exercise unrestricted routing, including assistance without notes.
foreach(scenario agent-conversation agent-routing agent-m8 agent-chat-ui agent-drives)
    if(TEST ${scenario})
        set_property(TEST ${scenario} APPEND PROPERTY ENVIRONMENT
            "SIMULACRUM_GROUNDING_CONFIG=${CMAKE_CURRENT_SOURCE_DIR}/grounding-off.json")
    endif()
endforeach()

add_executable(agent-grounding-tests test_grounding.cpp)
target_include_directories(agent-grounding-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/orchestration/consilium-coordinator/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../modules/consilium/submodules/behavior")
target_link_libraries(agent-grounding-tests PRIVATE agent-conversation Simulacrum::ChatInterface)
add_test(NAME agent-grounding COMMAND agent-grounding-tests)
set_tests_properties(agent-grounding PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20)

# Keep historical M1-M9 and baseline grounding suites on immediate-episode mode.
foreach(scenario agent-conversation agent-routing agent-m8 agent-chat-ui agent-drives
                 agent-objects agent-spontaneous agent-thinking agent-temporal agent-grounding)
    if(TEST ${scenario})
        set_property(TEST ${scenario} APPEND PROPERTY ENVIRONMENT
            "SIMULACRUM_MEMORY_CONFIG=${CMAKE_CURRENT_SOURCE_DIR}/consolidation-off.json")
    endif()
endforeach()

add_executable(agent-memory-pipeline-tests test_memory_pipeline.cpp)
target_link_libraries(agent-memory-pipeline-tests PRIVATE agent-conversation)
add_test(NAME agent-memory-pipeline COMMAND agent-memory-pipeline-tests)
set_tests_properties(agent-memory-pipeline PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-roles-tests test_agent_roles.cpp)
target_link_libraries(agent-roles-tests PRIVATE agent-conversation)
add_test(NAME agent-roles COMMAND agent-roles-tests)
set_tests_properties(agent-roles PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-utterance-tests test_utterance.cpp)
target_link_libraries(agent-utterance-tests PRIVATE agent-conversation)
add_test(NAME agent-utterance COMMAND agent-utterance-tests)
set_tests_properties(agent-utterance PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-orchestrator-tests test_orchestrator.cpp)
target_link_libraries(agent-orchestrator-tests PRIVATE agent-conversation)
add_test(NAME agent-orchestrator COMMAND agent-orchestrator-tests)
set_tests_properties(agent-orchestrator PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-retrieval-worker-tests test_retrieval_worker.cpp)
target_link_libraries(agent-retrieval-worker-tests PRIVATE agent-conversation)
add_test(NAME agent-retrieval-worker COMMAND agent-retrieval-worker-tests)
set_tests_properties(agent-retrieval-worker PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-web-browser-tests test_web_browser.cpp)
target_link_libraries(agent-web-browser-tests PRIVATE agent-conversation)
add_test(NAME agent-web-browser COMMAND agent-web-browser-tests)
set_tests_properties(agent-web-browser PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-note-store-tests test_note_store.cpp)
target_link_libraries(agent-note-store-tests PRIVATE agent-conversation)
add_test(NAME agent-note-store COMMAND agent-note-store-tests)
set_tests_properties(agent-note-store PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)

add_executable(agent-multitask-tests test_multitask.cpp)
target_link_libraries(agent-multitask-tests PRIVATE agent-conversation)
add_test(NAME agent-multitask COMMAND agent-multitask-tests)
set_tests_properties(agent-multitask PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25)
