#include "machina/machina.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <iostream>
#include <sys/resource.h>

using namespace simulacrum::machina;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) try {
    const std::string mode = argc == 2 ? argv[1] : "";
    if (mode == "configs") {
        for (auto path : {"config/llm.json", "config/llm_writer.json", "config/embedding.json",
                          "config/embedding.machina.json", "config/llm.machina.json"}) {
            try {
                auto cfg = load_model_config(path);
                std::cout << path << " OK " << cfg.backend << '\n';
            } catch (const std::exception& e) {
                std::cout << path << " rejected: " << e.what() << '\n';
            }
        }
        return 0;
    }
    if (mode != "single" && mode != "dual") return 2;
    auto cfg = load_model_config("config/llm.machina.json");
    Machina engine;
    MachinaConfig env;
    env.execution_mode = ExecutionMode::Sequential;
    env.max_concurrency = 1;
    engine.configure(ConfigSource<MachinaConfig>(env));
    auto run = [&](std::string tag, std::string id, std::string prompt, int limit) {
        ChatInput chat;
        chat.messages.push_back({"user", prompt});
        if (tag == "tool")
            chat.tools.push_back({"request_thinking", "Ask Thinking to analyze a topic.",
                R"({"type":"object","properties":{"topic":{"type":"string"}},"required":["topic"],"additionalProperties":false})"});
        GenerateRequest req;
        req.session_id = id;
        req.input = chat;
        req.options.max_tokens = limit;
        req.options.collect_metrics = true;
        req.abort_signal = std::make_shared<std::atomic<bool>>(false);
        auto start = Clock::now();
        auto ms = [&] { return std::chrono::duration<double,std::milli>(Clock::now()-start).count(); };
        double first = -1, abort = -1;
        std::string stream;
        Json events = Json::array();
        req.on_event = [&](const GenerateEvent& event) {
            events.push_back(event_kind_name(event.kind));
            if (auto p = std::get_if<TextDeltaData>(&event.payload); p && !p->text.empty()) {
                if (first < 0) first = ms();
                stream.append(p->text);
                if (tag == "cancel" && abort < 0) {
                    abort = ms();
                    req.abort_signal->store(true);
                }
            }
        };
        auto result = engine.generate(ConfigSource<ModelConfig>(cfg), req);
        double total = ms();
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage)) throw std::runtime_error("getrusage");
        auto out = result.value.as_text();
        Json row = {{"mode",mode},{"case",tag},{"session",id},{"first_ms",first},{"total_ms",total},
            {"abort_return_ms",abort < 0 ? -1 : total-abort},{"peak_rss_kib",usage.ru_maxrss},
            {"status",operation_status_name(result.status)},{"error",result.error_message},
            {"finish",finish_reason_name(result.value.finish_reason)},{"stream",stream},
            {"text",out ? out->text : ""},{"events",events}};
        std::cout << row.dump() << std::endl;
        if (!result.ok() && tag != "cancel") throw std::runtime_error(result.error_message);
    };
    for (int i=0; i<4; ++i)
        run(i ? "warm" : "cold", mode=="dual" && i%2 ? "thinking" : "speaker",
            "Jawab dengan satu angka saja. Berapa 2+2?", 8);
    if (mode=="dual") {
        run("cancel","thinking","Tuliskan angka satu sampai seratus secara berurutan.",64);
        run("recovery","speaker","Jawab dengan satu angka saja. Berapa 2+2?",8);
        run("tool","thinking","Call request_thinking with topic exactly 'RAM'. Only use the tool.",64);
        run("envelope","speaker",R"(Return exactly this JSON without markdown: {"type":"public","text":"Empat"})",32);
    }
    engine.shutdown();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
