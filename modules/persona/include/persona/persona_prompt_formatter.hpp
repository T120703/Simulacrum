#pragma once

#include "persona/emotion_model.hpp"
#include "persona/greeting_manager.hpp"
#include "persona/persona_store.hpp"

#include <string>
#include <vector>

namespace simulacrum::persona {

enum class PromptFormatStyle : uint8_t {
    CompactBracket, // Default LAM: [PERSONA: ...] + [CONTOH GAYA]
    Markdown,
    Json
};

struct GuidanceFormatInput {
    std::string                   display_label;
    EmotionState                  emotion_state;
    std::vector<std::string>      tags;          // mis. "sapaan", "friksi", "startup", "pertanyaan berulang"
    std::vector<std::string>      header_notes;  // mis. blok [SITUASI SAPAAN] / [SAPAAN PEMBUKA TADI]
    std::vector<SelectedExemplar> exemplars;
};

struct GuidanceFormatOptions {
    PromptFormatStyle style             = PromptFormatStyle::CompactBracket;
    bool              include_dimensions = true;
    std::string       cue_label         = "User";
    std::string       reply_label       = "Assistant";
};

// Helper opsional terpisah dari PersonaEngine (mirip InstructionInjector di intent-injector).
// Mengubah data PersonaProfile & PersonaGuidance menjadi teks sesuai format yang diinginkan aplikasi.
class PersonaPromptFormatter {
public:
    static std::string format_identity_block(const PersonaProfile& profile);

    static std::string format_guidance_block(const GuidanceFormatInput& in,
                                             const GuidanceFormatOptions& opts = {});
};

} // namespace simulacrum::persona