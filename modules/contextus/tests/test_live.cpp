#include "runtime_fixture.hpp"
#include "machina/machina.hpp"
#include "memoria/runtime/machina_embedding_adapter.hpp"
#include <cstdlib>

int main() try {
    const char* embedding = std::getenv("CONTEXTUS_EMBEDDING_CONFIG");
    const char* llm = std::getenv("CONTEXTUS_LLM_MODEL");
    if (!embedding || !llm) {
        std::cout << "Set CONTEXTUS_EMBEDDING_CONFIG and CONTEXTUS_LLM_MODEL\n";
        return 77;
    }
    Temp tmp;
    auto config = test_config(tmp);
    auto embedder = std::make_shared<memoria::MachinaEmbeddingAdapter>();
    require(embedder->initialize(embedding), "embedding initialization failed");
    const auto vector = embedder->embed("proyek");
    require(!vector.empty(), "empty embedding");
    std::cout << "Embedding dimension " << vector.size() << std::endl;
    Profile profile{"live", 512, {{"intent", 1, IntentBinding{"chat", "chat.intent"}},
                                  {"memory", 1, std::nullopt, true}}};
    profile.memoria_storage_dir = (tmp.dir / "db").string();
    profile.intent_phase = profile.memoria_phase = Phase::Both;
    const std::string question = "Apa kode proyek Kenari?";
    const std::string code = "ZEBRA742";
    const std::string fact = "Kode proyek Kenari adalah " + code;
    {
        memoria::MemoriaStore store;
        config.storage_dir = profile.memoria_storage_dir;
        auto opened = store.open(config, embedder);
        require(opened.ok(), opened.error_message);
        require(!store.is_lexical_only(), "vector search unavailable");
        consilium::runtime::MemoriaIntentRetriever adapter(store, {{"chat","chat.intent"}});
        ci::IntentPackConfig pack;
        pack.pack_id = "chat";
        ci::IntentRecord ask, answer;
        ask.key = "ask_code";
        answer.key = "give_code";
        ask.pack_id = answer.pack_id = "chat";
        ask.examples = {question};
        answer.examples = {code, "Kode proyek Anggrek adalah DELTA903"};
        adapter.upsert_group(pack, {ask, answer});
        for (const auto& text : {fact, std::string("Kode proyek Anggrek adalah DELTA903")}) {
            auto added = store.add("fact", memoria::Json{{"llm_content", {{"text", text}}}});
            require(added.ok(), added.error_message);
        }
        require(store.flush().ok(), "flush failed");
    }
    Runtime runtime(profile, config, {}, embedder);
    machina::Machina engine;
    machina::MachinaConfig env;
    env.session_cache_path = (tmp.dir / "sessions").string();
    engine.configure(machina::ConfigSource<machina::MachinaConfig>(env));
    machina::ModelConfig model;
    model.modality = machina::Modality::Llm;
    model.backend = "llama_cpp";
    model.path = llm;
    model.context_length = 512;
    model.threads = 2;
    machina::LlmParams params;
    params.thinking_mode = "disabled";
    params.sampler.mode = "greedy";
    model.llm = params;
    auto generate = [&](const std::string& input, const Assembly& assembly) {
        for (const auto& e : assembly.entries) std::cout << "input " << e.source << " " << e.content << std::endl;
        require(assembly.entries.size() == 2 && assembly.entries[0].content == "ask_code" &&
                assembly.entries[1].content == fact, "input intent or recall mismatch");
        machina::ChatMessage msg;
        msg.role = "user";
        msg.content = "Extract the project ID. Return a single alphanumeric word. Example: Kode proyek Mawar adalah ABC123 -> ABC123.\n";
        for (const auto& e : assembly.entries) msg.content += e.source + ": " + e.content + "\n";
        msg.content += input + "\nID only ->";
        machina::ChatInput chat;
        chat.messages.push_back(msg);
        machina::GenerateRequest req;
        req.input = chat;
        req.options.max_tokens = 24;
        req.options.strip_thinking = true;
        auto result = engine.generate(machina::ConfigSource<machina::ModelConfig>(model), req);
        require(result.ok() && result.value.as_text(), "LLM failed " + result.error_message);
        return result.value.as_text()->text;
    };
    auto turn = runtime.run_turn(Contextus{}, 1, question, generate);
    std::cout << "LLM output " << turn.output << std::endl;
    for (const auto& e : turn.after_output.entries)
        std::cout << "after " << e.source << " " << e.content << std::endl;
    require(turn.output == code, "LLM answer mismatch");
    const auto& after = turn.after_output.entries;
    require(after.size() == 2 && after[0].content == "give_code" &&
            after[1].content == fact, "output intent or recall mismatch");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
