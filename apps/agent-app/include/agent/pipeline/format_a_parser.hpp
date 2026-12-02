#pragma once

#include "memory/memory_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct ParsedEpisodeDraft {
    std::string              domain       = "Umum";
    std::string              topic_name   = "Umum";
    std::string              topic_label  = "Umum/Umum";
    int64_t                  from_turn    = 0;
    int64_t                  to_turn      = 0;
    std::string              title;
    std::string              summary;
    std::vector<std::string> events;
    bool                     extract_atomic = true;
};

enum class AtomicOpKind : uint8_t {
    Add,
    Reinforce,
    Supersede,
    Contradict,
    None
};

const char* atomic_op_kind_name(AtomicOpKind k);

struct ParsedLinkRef {
    memory::RelationType relation      = memory::RelationType::RelatedTo;
    int                  candidate_num = 0; // 1-based (#1..#K)
};

struct ParsedAtomicOp {
    AtomicOpKind               action        = AtomicOpKind::None;
    int                        target_num    = 0;     // 1-based (#k) untuk REINFORCE/SUPERSEDE/CONTRADICT
    bool                       promote       = false; // opsional pada REINFORCE
    std::string                scope         = "topic";
    std::string                kind          = "fact"; // decision|preference|fact|state|procedure|doc_anchor
    memory::EpistemicLevel     epistemic     = memory::EpistemicLevel::Observation;
    std::string                text;
    std::vector<std::string>   entities;
    std::vector<ParsedLinkRef> links;
};

// Parser deterministik untuk output LLM berformat Blok Teks Terstruktur (Pilihan A LAM v2).
class FormatAParser {
public:
    static std::vector<ParsedEpisodeDraft> parse_episodes(const std::string& raw_output);
    static std::vector<ParsedAtomicOp>     parse_atomic_ops(const std::string& raw_output);

    // Normalisasi "Proyek/LAM" -> topic_id deterministik "T-PROYEK-LAM"
    static std::string make_topic_id(const std::string& domain, const std::string& topic_name);
};

} // namespace simulacrum::agent
