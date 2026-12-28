#include "runtime_fixture.hpp"

int main() try {
    Temp tmp;
    auto config = test_config(tmp);
    Profile profile{"chat", 512, {{"intent", 1, IntentBinding{"chat", "chat.intent"}},
                                  {"memory", 1, std::nullopt, true}}};
    profile.memoria_storage_dir = (tmp.dir / "db").string();
    profile.intent_phase = profile.memoria_phase = Phase::Both;
    {
        memoria::MemoriaStore store;
        config.storage_dir = profile.memoria_storage_dir;
        auto opened = store.open(config);
        require(opened.ok(), opened.error_message);
        consilium::runtime::MemoriaIntentRetriever adapter(store, {{"chat","chat.intent"}});
        ci::IntentPackConfig pack;
        pack.pack_id = "chat";
        std::vector<ci::IntentRecord> records;
        for (std::string text : {"hello friend", "goodbye world"}) {
            ci::IntentRecord r;
            r.key = text == "hello friend" ? "greet" : "leave";
            r.pack_id = "chat";
            r.threshold = 0.01f;
            r.examples = {text};
            records.push_back(r);
            auto added = store.add("fact", memoria::Json{{"llm_content", {{"text", text}}}});
            require(added.ok(), added.error_message);
        }
        adapter.upsert_group(pack, records);
        require(store.flush().ok(), "flush");
    }
    config.storage_dir.clear();
    Contextus context;
    auto generate = [](const std::string& input, const Assembly&) {
        require(input == "hello friend", "wrong input");
        return "goodbye world";
    };
    {
        Runtime runtime(profile, config);
        auto turn = runtime.run_turn(context, 1, "hello friend", generate);
        for (const auto* assembly : {&turn.input, &turn.after_output}) {
            const bool input = assembly == &turn.input;
            require(assembly->entries.size() == 2, "expected intent and memory, got " +
                    std::to_string(assembly->entries.size()) +
                    (assembly->entries.empty() ? "" : assembly->entries.front().content));
            require(assembly->entries[0].content == (input ? "greet" : "leave"), "wrong intent");
            require(assembly->entries[1].content == (input ? "hello friend" : "goodbye world"),
                    "wrong recall " + assembly->entries[1].content);
        }
    }
    {
        profile.intent_phase = Phase::Input;
        profile.memoria_phase = Phase::AfterOutput;
        Runtime runtime(profile, config);
        auto turn = runtime.run_turn(context, 2, "hello friend", generate);
        require(turn.input.entries.size() == 1 && turn.input.entries.front().content == "greet" &&
                turn.after_output.entries.size() == 1 &&
                turn.after_output.entries.front().content == "goodbye world", "split phases");
    }
    for (bool intent : {true, false}) {
        profile.intent_enabled = intent;
        profile.memoria_enabled = !intent;
        profile.intent_phase = Phase::AfterOutput;
        profile.memoria_phase = Phase::Input;
        Runtime runtime(profile, config);
        auto single = runtime.run_turn(context, 3, "hello friend", generate);
        const auto& enabled = intent ? single.after_output : single.input;
        const auto& skipped = intent ? single.input : single.after_output;
        require(skipped.entries.empty() && enabled.entries.size() == 1 &&
                enabled.entries.front().content == (intent ? "leave" : "hello friend"),
                "independent switches");
    }
    profile.intent_enabled = profile.memoria_enabled = false;
    profile.pipeline = {IntentStrategy::Discretio, "unused", "unused"};
    profile.intent_enabled = true;
    bool rejected = false;
    try { Runtime invalid(profile, config); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "missing Discretio embedder accepted");
    profile.intent_enabled = false;
    profile.memoria_storage_dir.clear();
    Runtime disabled(profile, {});
    auto turn = disabled.run_turn(context, 3, "hello friend", generate);
    require(turn.input.entries.empty() && turn.after_output.entries.empty(), "disabled");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
