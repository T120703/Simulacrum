#include "thinking.hpp"
#include <sstream>
#include <cstdlib>
#include "chat-interface/chat_cli.hpp"
#include "machina/machina.hpp"
#include <algorithm>
#include <iostream>

using namespace simulacrum;

int main(int argc, char** argv) try {
    if (argc > 3 || (argc > 1 && std::string(argv[1]) == "--help")) {
        std::cout << "simulacrum-agent [model.machina.json [pesan]]\n";
        return argc > 3 ? 2 : 0;
    }
    const auto model = machina::load_model_config(argc > 1 ? argv[1] : "config/llm.machina.json");
    constexpr size_t response = 512;
    const size_t reserve = response + 128 + (model.llm ? model.llm->system_prompt.size() : 0);
    if (model.modality != machina::Modality::Llm || model.context_length <= reserve)
        throw std::invalid_argument("Perlu model LLM dengan context_length yang memadai.");
    const size_t budget = std::min<size_t>(4096, model.context_length - reserve);
    machina::Machina engine;
    const char* storage = std::getenv("SIMULACRUM_AGENT_STORAGE");
    agent::Conversation conversation(storage ? storage : "");
    const auto env = machina::load_machina_config(conversation.runtime());
    engine.configure(machina::ConfigSource<machina::MachinaConfig>(env));
    auto think = [&](const machina::GenerateRequest& request) {
        const auto result = engine.generate(machina::ConfigSource<machina::ModelConfig>(model),request);
        if (!result.ok()) throw std::runtime_error(result.error_message);
        const auto* text = result.value.as_text();
        if (!text || (result.value.finish_reason != machina::FinishReason::EOG &&
                      result.value.finish_reason != machina::FinishReason::StopString))
            throw std::runtime_error("Thinking tidak menghasilkan keluaran lengkap.");
        return text->text;
    };
    auto thinking = std::make_unique<agent::ThinkingLoop>(conversation,budget,think);
    std::string event;
    bool finished = false;
    std::once_flag loaded;
    // The UI acknowledges only after joining its generation worker.
    auto delivered = [&](const std::string& text, bool complete) {
        conversation.acknowledge(event, text, complete && finished);
    };
    auto process = [&](const std::string& input, ui::InferenceStats& stats,
                       const ui::GenerationCallbacks& cb) -> std::string {

        agent::ThinkingLoop::SpeakerSlot turn_slot(*thinking);
        finished = false;
        auto turn = conversation.begin(input, budget);
        event = turn.event;
        // RK3588 cold load can exceed the entire assistance budget.
        std::call_once(loaded, [&] {
            engine.preload(machina::ConfigSource<machina::ModelConfig>(model));
        });
        auto reply = thinking->respond(turn,[&](machina::GenerateRequest req) {
            req.on_event = [&](const machina::GenerateEvent& event) {
                if (auto p = std::get_if<machina::PromptReadyData>(&event.payload); p && cb.on_prompt_ready)
                    cb.on_prompt_ready(p->prompt_tokens);
            };
            auto result = engine.generate(machina::ConfigSource<machina::ModelConfig>(model), req);
            if (!result.ok()) throw std::runtime_error("Generasi Speaker gagal.");
            const auto* out = result.value.as_text();
            if (!out || (result.value.finish_reason!=machina::FinishReason::EOG &&
                         result.value.finish_reason!=machina::FinishReason::StopString))
                throw std::runtime_error("Respons Speaker tidak lengkap.");
            const auto& m = result.value.metrics;
            stats = {static_cast<size_t>(std::max(0, m.prompt_tokens)), m.prompt_time_ms, m.prefill_tps, m.cache_hit,
                     m.reused_tokens, m.reuse_time_ms, m.reuse_tps, static_cast<size_t>(std::max(0, m.gen_tokens)),
                     m.gen_time_ms, m.generation_tps, m.total_time_ms, m.context_size, m.context_usage_percent};
            return out->text;
        },cb.abort_signal);
        if (cb.abort_signal && cb.abort_signal->load()) return {};
        finished = !reply.empty();
        if (finished && cb.on_token) cb.on_token(reply);
        return reply;
    };
    if (argc == 3) {
        ui::InferenceStats stats;
        auto response = process(argv[2], stats, {});
        std::cout << response << std::endl;
        if (!std::cout) throw std::runtime_error("Output gagal dikirim.");
        delivered(response, true);
    } else {
        ui::ChatCLI cli({"Simulacrum", model.path}, process, [&](const std::string& cmd) {
            if (cmd == "/clear") conversation.clear();
            std::istringstream command(cmd);
            std::string action, topic;
            command >> action;
            if (action == "/help") {
                cli.add_message("system","/think topik | /urgent topik | /after detik topik | /agenda");
                return false;
            }
            if (action == "/agenda") {
                cli.add_message("system",thinking->status());
                return true;
            }
            if (action != "/think" && action != "/urgent" && action != "/after") return false;
            int seconds = 0;
            if (action == "/after" && (!(command >> seconds) || seconds<0 || seconds>86400)) {
                cli.show_error("Gunakan /after 0–86400 topik");
                return true;
            }
            std::getline(command >> std::ws,topic);
            try {
                const auto id = thinking->schedule(topic,action=="/urgent",std::chrono::seconds(seconds));
                cli.add_message("system","Agenda Thinking #"+std::to_string(id));
            } catch (const std::exception& e) { cli.show_error(e.what()); }
            return true;
        });
        cli.set_delivery_handler([&](const std::string& text, bool complete) {
            try { delivered(text, complete); }
            catch (const std::exception& e) { cli.show_error(e.what()); }
        });
        cli.set_context_size(model.context_length);
        cli.run();
    }
    thinking.reset(); // Abort and join before releasing the shared model.
    engine.shutdown();
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Simulacrum: " << e.what() << '\n';
    return 1;
}
