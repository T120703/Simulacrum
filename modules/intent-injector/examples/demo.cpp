// Contoh pemakaian standalone: klasifikasi teks + state, lalu caller
// memutuskan sendiri apakah memakai InstructionInjector.
//
// Usage:
//   intent-injector-demo <embedding.json> [intents.json] [teks]
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "intent-injector/instruction_injector.hpp"
#include "runtime-engine/runtime.hpp"

#include <iostream>

using namespace simulacrum;

static void print_result(const intent::IntentResult& r) {
    std::cout << "  status=" << intent::intent_status_name(r.status)
              << " mode=" << r.mode
              << " primary=" << (r.primary_intent.empty() ? "-" : r.primary_intent)
              << " confidence=" << r.confidence
              << " (" << r.elapsed_ms << " ms)\n";
    for (const auto& m : r.matches) {
        std::cout << "    [text ] " << m.key << " score=" << m.score
                  << " thr=" << m.threshold
                  << (m.accepted ? " ACCEPTED" : " rejected")
                  << " src=" << intent::intent_source_name(m.source) << "\n";
    }
    for (const auto& m : r.state_matches) {
        std::cout << "    [state] " << m.key << " (trigger fires)\n";
    }
    std::cout << "  enriched state:\n";
    for (const auto& [k, v] : r.state.data) {
        std::cout << "    " << k << " = " << v << "\n";
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: intent-injector-demo <embedding.json> [intents.json] [teks]\n";
        return 1;
    }
    const std::string emb_config  = argv[1];
    const std::string defs_path   = argc > 2 ? argv[2] : "examples/intents.json";
    const std::string user_text   = argc > 3 ? argv[3] : "ulangi jawabanmu tentang AI";

    try {
        engine::Runtime runtime;
        runtime.configure_engine(engine::EngineConfig{});

        auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
        if (!adapter->initialize(emb_config)) {
            std::cerr << "Gagal initialize embedding adapter (cek embedding.json & model)\n";
            return 1;
        }
        std::cout << "Embedding identity: " << adapter->identity_fingerprint() << "\n\n";

        auto defs = std::make_shared<intent::IntentDefinitionSet>(
            intent::load_definitions_from_json(defs_path));

        intent::IntentRecognizer recognizer(adapter, defs);
        if (!recognizer.build_prototypes()) {
            std::cerr << "Gagal membangun prototype\n";
            return 1;
        }

        // [A] Query hybrid: teks + state sistem
        intent::IntentQuery q;
        q.text = user_text;
        q.state.set("turn_count", 12);
        q.state.set("mode", "chat");
        q.state.set("context_usage_percent", 91.0f);

        std::cout << "[A] Query: \"" << user_text << "\" + state sistem\n";
        auto result = recognizer.process(q);
        print_result(result);

        // [B] Caller memutuskan tindakan: helper injector opsional
        intent::InstructionInjector injector;
        injector.register_rule({
            "rag_filter",
            [](const intent::SystemState& s) { return s.has("rag.role_filter"); },
            [](const intent::SystemState& s) {
                return "Filter memori: role=" + s.get_string("rag.role_filter");
            },
            100, "prefix", "[FILTER]", ""
        });
        injector.register_rule({
            "brevity",
            [](const intent::SystemState& s) { return s.get_bool("hint.brevity"); },
            [](const intent::SystemState&) { return "Context hampir penuh. Jawab singkat."; },
            90, "prefix", "", ""
        });
        std::cout << "\n[B] Teks setelah injector (keputusan caller):\n  "
                  << injector.inject(user_text, result.state) << "\n";

        // [C] State-only: tanpa teks sama sekali
        intent::IntentQuery sq;
        sq.state.set("context_usage_percent", 95.0f);
        std::cout << "\n[C] State-only query (tanpa teks):\n";
        print_result(recognizer.process(sq));

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[Fatal] " << e.what() << "\n";
        return 1;
    }
}