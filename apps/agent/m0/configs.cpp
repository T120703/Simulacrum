#include "machina/config.hpp"
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include "memoria/engine/memoria_config.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

using namespace simulacrum;
int main() {
    for (auto path : {"config/intents.lam.v5.json", "config/intents.tool.v5.json"}) {
        std::cout << path << " ";
        try {
            std::ifstream in(path);
            if (!in) return 2;
            std::ostringstream data;
            data << in.rdbuf();
            auto defs = consilium::intentio::parse_pipeline_definitions(data.str());
            std::cout << defs.packs.size() << " packs, " << defs.records.size() << " records\n";
        } catch (const std::exception& e) { std::cout << e.what() << '\n'; }
    }
    try {
        auto cfg = memoria::load_memoria_config("config/memory.json");
        std::cout << "memory storage_dir=" << cfg.storage_dir << '\n';
    } catch (const std::exception& e) { std::cout << "memory: " << e.what() << '\n'; }
    for (auto path : {"config/runtime.json","config/runtime.cognitive_exp.json"}) {
        std::cout << path << " ";
        try {
            auto cfg = machina::load_machina_config(path);
            std::cout << "session=" << cfg.session.default_session_id
                      << " cache=" << cfg.session_cache_path << '\n';
        } catch (const std::exception& e) { std::cout << e.what() << '\n'; }
    }
}
