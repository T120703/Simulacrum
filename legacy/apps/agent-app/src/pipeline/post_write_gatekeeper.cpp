#include "agent/pipeline/post_write_gatekeeper.hpp"

#include <algorithm>
#include <cctype>

namespace simulacrum::agent {

namespace {

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

} // namespace

PostWriteGatekeeper::PostWriteGatekeeper(const ConsolidationConfig& cfg) : cfg_(cfg) {}

std::string PostWriteGatekeeper::clamp_sentences(const std::string& text, size_t max_sentences) {
    const std::string clean = trim_ws(text);
    if (clean.empty() || max_sentences == 0) return clean;

    size_t count = 0;
    for (size_t i = 0; i < clean.size(); ++i) {
        const char c = clean[i];
        if (c == '.' || c == '!' || c == '?') {
            const bool end_of_sentence =
                (i + 1 == clean.size()) || std::isspace(static_cast<unsigned char>(clean[i + 1]));
            if (end_of_sentence) {
                ++count;
                if (count >= max_sentences) {
                    return trim_ws(clean.substr(0, i + 1));
                }
            }
        }
    }
    return clean;
}

GatekeeperReport PostWriteGatekeeper::filter(const std::vector<ParsedAtomicOp>& raw_ops,
                                             const std::vector<memory::MemoryRecord>& candidates,
                                             bool batch_has_priority_remember,
                                             const memory::MemoryStore* store) const {
    GatekeeperReport rep;
    const int max_k = static_cast<int>(candidates.size());

    for (const auto& orig : raw_ops) {
        if (orig.action == AtomicOpKind::None) continue;

        ValidatedAtomicOp vop;
        vop.op = orig;

        // Gerbang 2: Penjaga Nomor Target (#k wajib valid pada [1..K])
        const bool needs_target = (vop.op.action == AtomicOpKind::Reinforce ||
                                   vop.op.action == AtomicOpKind::Supersede ||
                                   vop.op.action == AtomicOpKind::Contradict);
        if (needs_target) {
            if (vop.op.target_num < 1 || vop.op.target_num > max_k) {
                rep.notes.push_back("Gerbang#2: tolak target #" + std::to_string(vop.op.target_num) +
                                    " di luar batas [1.." + std::to_string(max_k) + "]");
                continue;
            }
            const auto& target_rec = candidates[static_cast<size_t>(vop.op.target_num - 1)];
            vop.resolved_target_id = target_rec.system.memory_id;

            // Gerbang 1: Penjaga Hierarki Epistemik
            // hypothesis dilarang meng-supersede user_fact -> downgrade deterministik ke CONTRADICT
            if (vop.op.action == AtomicOpKind::Supersede &&
                !memory::can_supersede_epistemic(vop.op.epistemic, target_rec.system.epistemic)) {
                vop.op.action = AtomicOpKind::Contradict;
                rep.notes.push_back("Gerbang#1: downgrade SUPERSEDE #" + std::to_string(vop.op.target_num) +
                                    " (hypothesis vs user_fact) -> CONTRADICT");
            }
        }

        // Gerbang 3: Penjaga Kepadatan (wajib 1-2 kalimat padat untuk aksi yang menulis teks baru)
        if (vop.op.action != AtomicOpKind::Reinforce) {
            const std::string clamped = clamp_sentences(vop.op.text, cfg_.max_atomic_sentences);
            if (clamped.empty()) {
                rep.notes.push_back("Gerbang#3: tolak aksi tanpa TEXT");
                continue;
            }
            if (clamped.size() < trim_ws(vop.op.text).size()) {
                rep.notes.push_back("Gerbang#3: potong TEXT melebihi " +
                                    std::to_string(cfg_.max_atomic_sentences) + " kalimat");
            }
            vop.op.text = clamped;
        }

        // Resolusi LINK yang valid saja (abaikan #k out-of-range)
        for (const auto& lr : vop.op.links) {
            if (lr.candidate_num >= 1 && lr.candidate_num <= max_k) {
                const std::string& lid = candidates[static_cast<size_t>(lr.candidate_num - 1)].system.memory_id;
                if (lid != vop.resolved_target_id) {
                    vop.resolved_links.emplace_back(lr.relation, lid);
                }
            }
        }

        // Gerbang 4: Anti-Duplikasi Darurat (ADD terlalu mirip -> REINFORCE)
        if (vop.op.action == AtomicOpKind::Add && store && store->is_open() && !store->is_read_only()) {
            memory::MemorySearchQuery dq;
            dq.top_k     = 1;
            dq.min_score = cfg_.dedup_cosine_threshold;
            if (auto sr = store->search(vop.op.text, dq); sr && !sr.value.hits.empty()) {
                const auto& dup = sr.value.hits[0];
                vop.op.action          = AtomicOpKind::Reinforce;
                vop.resolved_target_id = dup.record.system.memory_id;
                rep.notes.push_back("Gerbang#4: dedup ADD (score=" + std::to_string(dup.score) +
                                    ") -> REINFORCE " + vop.resolved_target_id);
            }
        }

        rep.accepted_ops.push_back(std::move(vop));
    }

    // Gerbang 5: Pengaman [!INGAT]
    if (batch_has_priority_remember && rep.accepted_ops.empty()) {
        rep.missed_priority_remember = true;
        rep.notes.push_back("Gerbang#5: giliran [!INGAT] terlewat (0 aksi diterima)");
    }

    return rep;
}

} // namespace simulacrum::agent
