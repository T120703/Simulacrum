#include "thinking.hpp"
#include "machina/machina.hpp"
#include <iostream>
#include <filesystem>

using namespace simulacrum;
using namespace agent;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace {
struct Temp {
    fs::path path = fs::temp_directory_path() /
        ("agent-m2-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { if (!fs::create_directory(path)) throw std::runtime_error("temp directory"); }
    ~Temp() { std::error_code ec; fs::remove_all(path,ec); }
};

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F> void wait_for(F condition, const std::string& label, bool live=false) {
    auto end = std::chrono::steady_clock::now() + (live ? 600s : 5s);
    while (!condition()) {
        check(std::chrono::steady_clock::now()<end,"timeout: "+label);
        std::this_thread::sleep_for(2ms);
    }
}

std::string prompt(const machina::GenerateRequest& r) {
    return std::get<machina::ChatInput>(r.input).messages.back().content;
}
}

int main(int argc,char** argv) try {
    const bool live = argc==2 && std::string(argv[1])=="--live";
    Temp tmp;
    Conversation conversation(tmp.path.string());
    auto note = conversation.begin("Catat: proyek anggrek bernomor NILA47",4096);
    conversation.acknowledge(note.event,"Baik.",true);
    conversation.clear();

    machina::Machina engine;
    auto model = machina::load_model_config("config/llm.machina.json");
    if (live) engine.configure(machina::ConfigSource<machina::MachinaConfig>(
        machina::load_machina_config(conversation.runtime())));
    auto infer = [&](const machina::GenerateRequest& request) {
        auto result = engine.generate(machina::ConfigSource<machina::ModelConfig>(model),request);
        check(result.ok(),result.error_message);
        auto text = result.value.as_text();
        check(text && !text->text.empty() && result.value.finish_reason==machina::FinishReason::EOG,
              "incomplete generation");
        return text->text;
    };
    std::atomic<int> calls{0};
    std::atomic<bool> release_b{false};
    std::atomic<int> ready{0}, cancellations{0};
    std::string first;
    std::vector<std::string> prompts;
    {
        ThinkingLoop loop(conversation,4096,[&](const machina::GenerateRequest& req)->std::string {
            check(req.options.reset_session && req.session_id=="lam-thinking" && !req.on_event,
                  "Thinking must use private, fresh context");
            prompts.push_back(prompt(req));
            int n=++calls;
            if (n==2 || n==3 || n==7) {
                if (live && n!=7) {
                    auto interrupted = req;
                    interrupted.on_event = [&](const machina::GenerateEvent& event) {
                        if (event.kind != machina::EventKind::TextDelta) return;
                        ready = n;
                        wait_for([&]{return req.abort_signal->load();},"token cancellation");
                    };
                    auto r = engine.generate(machina::ConfigSource<machina::ModelConfig>(model),interrupted);
                    if (r.value.finish_reason==machina::FinishReason::Cancelled) ++cancellations;
                    return "FRAGMEN-BATAL";
                }
                ready = n;
                wait_for([&]{return req.abort_signal->load();},"abort",live);
                return "FRAGMEN-BATAL";
            }
            if (n==4) wait_for([&]{return release_b.load() || req.abort_signal->load();},"release B");
            std::string output = live ? infer(req) : "hasil-"+std::to_string(n);
            if (n==1) first=output;
            return output;
        });
        auto a = loop.schedule("proyek anggrek",false,150ms);
        auto state = [&](auto id,const std::string& status) {
            return loop.status().find("#"+std::to_string(id)+" "+status)!=std::string::npos;
        };
        check(state(a,"deferred") && !calls,"deferred work ran early");
        wait_for([&]{return ready==2;},"scheduled A: "+loop.status(),live);
        {
            ThinkingLoop::SpeakerSlot slot(loop);
            check(state(a,"active 1/2"),"greeting paused activity");
            auto hello = conversation.begin("halo",4096);
            for (auto& m : hello.speaker.messages)
                check(m.content.find(first)==std::string::npos,"internal result leaked to Speaker");
            machina::GenerateRequest req;
            req.input = hello.speaker;
            req.options.max_tokens = 96;
            conversation.acknowledge(hello.event,live ? infer(req) : "Halo!",true);
            check(calls==2,"device shared concurrently");
        }
        wait_for([&]{return ready==3;},"A after greeting",live);
        auto b = loop.schedule("prioritas bunga melati",true);
        wait_for([&]{return calls>=4;},"B started");
        check(state(a,"paused 1/2") && state(b,"active 0/2"),"Voluntas interruption");
        release_b = true;
        wait_for([&]{return state(a,"completed 2/2");},"A resume",live);
        check(!live || cancellations==2,"expected two Machina cancellations");
        check(state(b,"completed 2/2") && calls==6,"completed B then A");
        check(prompts.at(3).find("melati")!=std::string::npos &&
              prompts.at(3).find(first)==std::string::npos,"B context isolation");
        check(prompts.at(1)==prompts.at(2) && prompts.at(1)==prompts.at(5) &&
              prompts.at(5).find("NILA47")!=std::string::npos &&
              prompts.at(5).find(memoria::Json(first).dump())!=std::string::npos &&
              prompts.at(5).find("FRAGMEN-BATAL")==std::string::npos,"checkpoint reconstruction");
        std::this_thread::sleep_for(60ms);
        check(calls==6 && conversation.memory().stats().count_by_sector["episode"]==2,
              "idle inference or internal output persisted");
        std::cout << loop.status() << std::flush;
        loop.schedule("uji shutdown");
        wait_for([&]{return calls==7;},"shutdown activity");
    }
    if (live) engine.shutdown();
    std::cout << "PASS M2\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
