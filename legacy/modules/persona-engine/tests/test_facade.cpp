#include "persona-engine/persona_engine.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

static void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

int main() {
    using namespace simulacrum::persona_engine;

    PlutchikEmotionModel em_model;
    EmotionPolicy pol;
    auto base = em_model.make_baseline(pol, 1000);
    require(base.primary_tag == "neutral", "emotion-model via facade");

#if PERSONA_ENGINE_HAS_PERSONA
    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto tmp = std::filesystem::temp_directory_path() /
                     ("persona-facade-" + std::to_string(tick));
    std::filesystem::create_directories(tmp);

    PersonaConfig cfg;
    cfg.db_path = (tmp / "persona.sqlite").string();

    PersonaEngine engine;
    require(engine.open(cfg).ok(), "persona open via facade");
    auto app = engine.appraise(PersonaStimulus::from_prompt("halo", "user", 2000));
    require(app.ok(), "persona appraise via facade");
    auto guid = engine.select_guidance(GuidanceQuery::from_appraisal(app.value));
    require(guid.ok(), "persona select_guidance via facade");
    const std::string blk = PersonaPromptFormatter::format_guidance_block(guid.value.to_format_input());
    require(blk.find("[PERSONA:") != std::string::npos, "formatter via facade");
    engine.close();

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
#endif

    std::cout << "[PASS] persona-engine facade test\n";
    return 0;
}
