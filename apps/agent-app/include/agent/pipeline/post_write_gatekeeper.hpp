#pragma once

#include "agent/app/agent_config.hpp"
#include "agent/pipeline/format_a_parser.hpp"
#include "memory/memory_store.hpp"

#include <string>
#include <utility>
#include <vector>

namespace simulacrum::agent {

struct ValidatedAtomicOp {
    ParsedAtomicOp op;
    std::string    resolved_target_id; // memory_id asli dari kandidat #k atau hasil dedup
    std::vector<std::pair<memory::RelationType, std::string>> resolved_links;
};

struct GatekeeperReport {
    std::vector<ValidatedAtomicOp> accepted_ops;
    std::vector<std::string>       notes; // catatan koreksi/downgrade untuk debug log
    bool                           missed_priority_remember = false;
};

// 5 Gerbang Validasi Deterministik LAM v2 Bab 7.5 sebelum menulis ke MemoryStore:
//  1. Penjaga Hierarki Epistemik (hypothesis dilarang supersede user_fact -> downgrade CONTRADICT)
//  2. Penjaga Nomor Target (#k wajib berada di [1..K])
//  3. Penjaga Kepadatan (TEXT padat 1-2 kalimat)
//  4. Anti-Duplikasi Darurat (ADD hampir identik secara kosinus -> konversi REINFORCE)
//  5. Pengaman [!INGAT] (deteksi jika giliran priority_marked terlewat/NONE)
class PostWriteGatekeeper {
public:
    explicit PostWriteGatekeeper(const ConsolidationConfig& cfg);

    GatekeeperReport filter(const std::vector<ParsedAtomicOp>& raw_ops,
                            const std::vector<memory::MemoryRecord>& candidates,
                            bool batch_has_priority_remember,
                            const memory::MemoryStore* store) const;

    static std::string clamp_sentences(const std::string& text, size_t max_sentences);

private:
    ConsolidationConfig cfg_;
};

} // namespace simulacrum::agent
