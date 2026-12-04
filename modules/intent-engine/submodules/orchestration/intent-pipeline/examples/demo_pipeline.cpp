// Demo standalone lengkap: IntentRecognizer + ActionExecutor + InstructionInjector.
#include "intent-pipeline/intent_pipeline.hpp"
#include "intent-recognizer/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

#include <iostream>

using namespace simulacrum;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: intent-pipeline-demo <embedding.json> [intents.json] [teks]\n";
        return 1;
    }
    const std::string emb_config = argv[1];
    const std::string defs_path = argc > 2 ? argv[2] : "../intent-recognizer/examples/intents.json";
    const std::string user_text = argc > 3 ? argv[3] : "ulangi jawabanmu tentang AI";

    try {
        engine::Runtime runtime;
        runtime.configure_engine(engine::EngineConfig{});

        auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
        if (!adapter->initialize(emb_config)) {
            std::cerr << "Gagal initialize embedding adapter\n";
            return 1;
        }

        auto pdefs = intent::load_pipeline_definitions_from_json(defs_path);
        intent::IntentPipeline pipeline(adapter, std::move(pdefs));
        if (!pipeline.build_prototypes()) {
            std::cerr << "Gagal membangun prototype\n";
            return 1;
        }

        pipeline.injector().register_rule({
            "rag_filter",
            [](const intent::SystemState& s) { return s.has("rag.role_filter"); },
            [](const intent::SystemState& s) {
                return "Filter memori: role=" + s.get_string("rag.role_filter");
            },
            100, "prefix", "[FILTER]", ""
        });

        intent::IntentQuery q;
        q.text = user_text;
        q.state.set("turn_count", 12);
        q.state.set("mode", "chat");
        q.state.set("context_usage_percent", 91.0f);

        auto res = pipeline.process(q);
        std::cout << "Primary intent : " << res.intent.primary_intent
                  << " (" << res.intent.confidence << ")\n";
        std::cout << "Final prompt   :\n" << res.final_prompt << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[Fatal] " << e.what() << "\n";
        return 1;
    }
}
