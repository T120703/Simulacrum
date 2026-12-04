#include "persona/persona_prompt_formatter.hpp"

#include <nlohmann/json.hpp>

#include <iomanip>
#include <locale>
#include <map>
#include <sstream>

namespace simulacrum::persona {

std::string PersonaPromptFormatter::format_identity_block(const PersonaProfile& profile) {
    std::ostringstream oss;
    oss << profile.identity_line;
    if (!profile.hard_constraints.empty() || !profile.forbidden_phrases.empty()) {
        oss << "\n\nBATASAN PERSONA & GAYA:\n";
        for (const auto& c : profile.hard_constraints) {
            if (!c.empty()) oss << "- " << c << "\n";
        }
        if (!profile.forbidden_phrases.empty()) {
            oss << "- Hindari frasa klise berikut: ";
            for (size_t i = 0; i < profile.forbidden_phrases.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << "\"" << profile.forbidden_phrases[i] << "\"";
            }
            oss << ".\n";
        }
    }
    return oss.str();
}

std::string PersonaPromptFormatter::format_guidance_block(const GuidanceFormatInput& in,
                                                          const GuidanceFormatOptions& opts) {
    const std::string label = in.display_label.empty() ? in.emotion_state.primary_tag : in.display_label;

    if (opts.style == PromptFormatStyle::Json) {
        nlohmann::json j = nlohmann::json::object();
        j["emotion"] = {
            {"model",     in.emotion_state.model_id},
            {"label",     label},
            {"primary",   in.emotion_state.primary_tag},
            {"intensity", in.emotion_state.intensity},
            {"dimensions", in.emotion_state.dimensions}
        };
        j["tags"]         = in.tags;
        j["header_notes"] = in.header_notes;
        nlohmann::json exs = nlohmann::json::array();
        for (const auto& ex : in.exemplars) {
            exs.push_back({{"cue", ex.exemplar.cue_text}, {"reply", ex.exemplar.reply_text}});
        }
        j["exemplars"] = std::move(exs);
        return j.dump();
    }

    std::ostringstream oss;
    oss.imbue(std::locale::classic());

    for (const auto& note : in.header_notes) {
        if (!note.empty()) {
            oss << note;
            if (note.back() != '\n') oss << "\n";
        }
    }

    if (opts.style == PromptFormatStyle::Markdown) {
        oss << "### Persona State\n- Emotion: **" << label << "**";
        if (opts.include_dimensions && !in.emotion_state.dimensions.empty()) {
            std::map<std::string, float> sorted_dims(
                in.emotion_state.dimensions.begin(), in.emotion_state.dimensions.end());
            oss << " (";
            bool first = true;
            for (const auto& [k, v] : sorted_dims) {
                if (!first) oss << ", ";
                oss << k << "=" << std::fixed << std::setprecision(2) << v;
                first = false;
            }
            oss << ")";
        }
        oss << "\n";
        if (!in.tags.empty()) {
            oss << "- Cues: ";
            for (size_t i = 0; i < in.tags.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << in.tags[i];
            }
            oss << "\n";
        }
        if (!in.exemplars.empty()) {
            oss << "### Style Examples\n";
            for (const auto& ex : in.exemplars) {
                oss << "- " << opts.cue_label << ": " << ex.exemplar.cue_text
                    << " -> " << opts.reply_label << ": " << ex.exemplar.reply_text << "\n";
            }
        }
        return oss.str();
    }

    // Default: CompactBracket (selaras dengan Posisi 3 LAM v2)
    oss << "[PERSONA: " << label;
    if (opts.include_dimensions && !in.emotion_state.dimensions.empty()) {
        std::map<std::string, float> sorted_dims(
            in.emotion_state.dimensions.begin(), in.emotion_state.dimensions.end());
        oss << " |";
        for (const auto& [k, v] : sorted_dims) {
            const std::string short_k = (k == "valence") ? "v" : ((k == "arousal") ? "a" : k);
            oss << " " << short_k << "=" << std::fixed << std::setprecision(2) << v;
        }
    }
    oss << "]";
    for (const auto& tag : in.tags) {
        if (!tag.empty()) oss << " [" << tag << "]";
    }
    oss << "\n";

    if (!in.exemplars.empty()) {
        oss << "[CONTOH GAYA]\n";
        for (const auto& ex : in.exemplars) {
            oss << "  " << opts.cue_label << ": " << ex.exemplar.cue_text
                << " -> " << opts.reply_label << ": " << ex.exemplar.reply_text << "\n";
        }
    }
    return oss.str();
}

} // namespace simulacrum::persona