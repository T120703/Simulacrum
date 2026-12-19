#include <nlohmann/json.hpp>
#include "agent/pipeline/context_assembler.hpp"

#include <algorithm>
#include <sstream>
#include <string_view>

namespace simulacrum::agent {

int32_t ContextAssembler::estimate_tokens(const std::string& text) {
    if (text.empty()) return 0;
    // Estimasi konservatif ramah UTF-8 (~3.5-4 karakter/token + overhead peran)
    return static_cast<int32_t>((text.size() + 3) / 4) + 4;
}

std::string ContextAssembler::build_static_prefix(
        const std::string& identity,
        const std::vector<std::string>& hard_constraints,
        const std::vector<std::string>& forbidden_phrases,
        const std::string& protocol_guidance) {
    std::ostringstream oss;
    oss << identity << "\n\n";

    if (!hard_constraints.empty() || !forbidden_phrases.empty()) {
        oss << "BATASAN PERSONA & GAYA:\n";
        for (const auto& c : hard_constraints) {
            if (!c.empty()) oss << "- " << c << "\n";
        }
        if (!forbidden_phrases.empty()) {
            oss << "- Hindari frasa klise berikut: ";
            for (size_t i = 0; i < forbidden_phrases.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << "\"" << forbidden_phrases[i] << "\"";
            }
            oss << ".\n";
        }
        oss << "- Gunakan nada yang disarankan dan jawab pesan pengguna dengan kata-katamu sendiri.\n\n";
    }

    oss << "ATURAN MEMBACA KONTEKS MEMORI:\n"
        << "1. Hierarki kebenaran epistemik: Fakta User > Observasi > Hipotesis.\n"
        << "2. Jika ada catatan di [MEMORI AKTIF] atau [EKSPANSI ASOSIASI], prioritaskan dan ikuti catatan tersebut sebagai acuan utama. Jika bertanda [!KONFLIK], sampaikan kedua sisi secara jujur.\n"
        << "3. Jangan mengarang fakta spesifik mengenai pengguna, keputusan, atau proyek yang tidak ada di memori. Jika hal spesifik tersebut belum tercatat, cukup sampaikan bahwa belum ada catatannya.\n"
        << "4. Untuk sapaan atau interaksi sosial, ikuti catatan memori sosial bila tersedia. Jawab pesan pengguna terakhir secara ringkas dan natural.";
    if (!protocol_guidance.empty()) oss << "\n\n" << protocol_guidance;
    return oss.str();
}

ContextAssembler::ContextAssembler(const ContextBudgetConfig& budget,
                                   const std::string& identity_prompt,
                                   AgentDebugLogger* logger)
    : budget_(budget),
      static_prompt_(build_static_prefix(identity_prompt, {}, {}, {})),
      static_prompt_tokens_(estimate_tokens(static_prompt_)),
      logger_(logger) {}

void ContextAssembler::update_static_prompt(
        const std::string& identity_prompt,
        const std::vector<std::string>& hard_constraints,
        const std::vector<std::string>& forbidden_phrases,
        const std::string& protocol_guidance) {
    static_prompt_        = build_static_prefix(identity_prompt, hard_constraints, forbidden_phrases, protocol_guidance);
    static_prompt_tokens_ = estimate_tokens(static_prompt_);
}

std::string ContextAssembler::render_position3(const RecallBundle& recall,
                                               const memory::MemoryStore* store,
                                               const std::string& warm_topic_label,
                                               const std::string& extra_position3) const {
    const bool has_recall = (!recall.empty() && store != nullptr);
    if (!has_recall && extra_position3.empty()) return "";

    std::ostringstream pos3;

    if (!extra_position3.empty()) {
        pos3 << extra_position3;
        if (extra_position3.back() != '\n') pos3 << "\n";
    }

    if (has_recall) {
        pos3 << "[ACUAN MEMORI]\nGunakan catatan memori di bawah sebagai acuan utama. Jika hanya sebagian pertanyaan tercatat, sampaikan bagian yang ada dan katakan sisanya belum tercatat.\n";
        if (!warm_topic_label.empty()) {
            pos3 << "[FOKUS TOPIK: " << warm_topic_label << "]\n";
        }

        if (!recall.shallow_items.empty()) {
            std::ostringstream block;
            int32_t used = 8;
            bool any = false;
            for (const auto& item : recall.shallow_items) {
                const std::string line = store->render_record(item.record);
                const int32_t cost = estimate_tokens(line);
                if (any && used + cost > budget_.pos3_shallow_max_tokens) break;
                if (any) block << "\n";
                block << line;
                used += cost;
                any = true;
            }
            if (any) {
                pos3 << "[MEMORI AKTIF]\n" << block.str() << "\n";
            }
        }

        if (!recall.expansion_items.empty()) {
            std::ostringstream block;
            int32_t used = 8;
            bool any = false;
            for (const auto& item : recall.expansion_items) {
                const std::string line = store->render_record(item.record);
                const int32_t cost = estimate_tokens(line);
                if (any && used + cost > budget_.pos3_expansion_max_tokens) break;
                if (any) block << "\n";
                block << line;
                used += cost;
                any = true;
            }
            if (any) {
                pos3 << "[EKSPANSI ASOSIASI]\n" << block.str() << "\n";
            }
        }
    }

    const auto context = pos3.str();
    if (context.empty()) return {};
    return "Catatan latar untuk membantu menjawab:\n" + context + "\nPesan pengguna:\n";
}

AssembledContext ContextAssembler::assemble(const std::string& user_input,
                                            const RecallBundle& recall,
                                            const memory::MemoryStore* store,
                                            const std::string& warm_topic_label,
                                            const std::string& extra_position3,
                                            bool fast_reply,
                                            bool skip_matching_trailing_user) const {
    AssembledContext out;
    out.pos1_tokens         = static_prompt_tokens_;
    out.ephemeral_position3 = render_position3(recall, store, warm_topic_label, extra_position3);
    constexpr size_t fast_context_bytes = 640;
    if (fast_reply && out.ephemeral_position3.size() > fast_context_bytes) {
        constexpr std::string_view suffix = "\n…\n\nPesan pengguna:\n";
        size_t end = fast_context_bytes - suffix.size();
        while ((static_cast<unsigned char>(out.ephemeral_position3[end]) & 0xc0) == 0x80) --end;
        out.ephemeral_position3.resize(end);
        out.ephemeral_position3 += suffix;
    }
    out.pos3_tokens         = estimate_tokens(out.ephemeral_position3);
    out.pos4_tokens         = estimate_tokens(user_input);

    // Hitung jatah aman untuk Posisi 2 agar total tidak melewati hard_n_ctx - max_response_tokens
    const int32_t max_prompt_hard = std::max(512, budget_.hard_n_ctx - budget_.max_response_tokens);
    const int32_t fixed_turn_cost = out.pos1_tokens + out.pos3_tokens + out.pos4_tokens;
    const int32_t max_pos2_hard   = std::max(0, max_prompt_hard - fixed_turn_cost);

    // Return-to-Normal: pada operasi harian usahakan muat di soft_budget_tokens,
    // tetapi izinkan memakai ruang luapan hingga max_pos2_hard untuk menjaga kesinambungan turn aktif.
    std::vector<WorkingTurn> selected;
    int32_t pos2_tok = 0;
    const auto history_budget = fast_reply ? std::min(256, max_pos2_hard) : max_pos2_hard;
    bool checked_trailing = false;
    for (auto it = working_.rbegin(); it != working_.rend(); ++it) {
        if (!checked_trailing) {
            checked_trailing = true;
            if (skip_matching_trailing_user && it->role == "user" && it->content == user_input) continue;
        }
        if (fast_reply && selected.size() == 2) break;
        if (pos2_tok + it->estimated_tokens > history_budget) break;
        selected.push_back(*it);
        pos2_tok += it->estimated_tokens;
    }
    std::reverse(selected.begin(), selected.end());

    // Pastikan urutan pesan tidak mulai dengan role "assistant" yatim
    if (!selected.empty() && selected.front().role == "assistant") {
        pos2_tok -= selected.front().estimated_tokens;
        selected.erase(selected.begin());
    }

    out.messages.reserve(selected.size() + 1);
    for (const auto& t : selected) {
        out.messages.push_back({t.role, t.content, {}, {}, {}, {}});
    }

    // Gabungkan Posisi 3 (ephemeral) + Posisi 4 (input user aktif) ke pesan user terakhir
    engine::GenerationRequest::ChatMessage active_user;
    active_user.role = "user";
    if (!out.ephemeral_position3.empty()) {
        active_user.content = out.ephemeral_position3 + user_input;
    } else {
        active_user.content = user_input;
    }
    out.messages.push_back(std::move(active_user));

    out.pos2_tokens        = pos2_tok;
    out.total_tokens       = fixed_turn_cost + pos2_tok;
    out.in_overflow_buffer = (out.total_tokens > budget_.soft_budget_tokens);

    if (logger_ && logger_->enabled()) {
        std::ostringstream summary;
        summary << "pos1=" << out.pos1_tokens
                << " pos2=" << out.pos2_tokens << "(" << selected.size() << " msgs)"
                << " pos3=" << out.pos3_tokens
                << " pos4=" << out.pos4_tokens
                << " total=" << out.total_tokens << "/" << budget_.soft_budget_tokens
                << (out.in_overflow_buffer ? "(OVERFLOW)" : "(soft)");

        TraceNodeInput node;
        node.tag         = LogTag::Context;
        node.depth       = fast_reply ? CognitiveDepth::Chat : CognitiveDepth::ReasoningPlanner;
        node.node_kind   = "context_assembly";
        node.summary     = summary.str();
        node.topic_id    = warm_topic_label;
        node.token_count = out.total_tokens;
        node.edge_rel    = "assembled_into";
        if (!recall.l2_node_id.empty())      node.parent_nodes.push_back(recall.l2_node_id);
        if (!recall.l1_node_id.empty()) node.parent_nodes.push_back(recall.l1_node_id);

        node.attrs_json = nlohmann::json{
            {"pos1", out.pos1_tokens},
            {"pos2", out.pos2_tokens},
            {"pos2_msgs", selected.size()},
            {"pos3", out.pos3_tokens},
            {"pos4", out.pos4_tokens},
            {"total", out.total_tokens},
            {"soft_budget", budget_.soft_budget_tokens},
            {"overflow", out.in_overflow_buffer},
            {"fast_reply", fast_reply}
        }.dump();

        if (logger_->config().split_long_logs) {
            nlohmann::json wturns = nlohmann::json::array();
            std::vector<TraceItemRef> refs;
            for (const auto& t : selected) {
                wturns.push_back({{"turn_id", t.turn_id}, {"role", t.role}, {"tokens", t.estimated_tokens}});
                if (t.turn_id > 0) refs.push_back({"turn", std::to_string(t.turn_id), "working_memory", 0.0f});
            }
            node.item_refs         = std::move(refs);
            node.artifact_category = "contexts";
            node.artifact_payload  = nlohmann::json{
                {"warm_topic_label", warm_topic_label},
                {"fast_reply", fast_reply},
                {"working_turns", std::move(wturns)},
                {"ephemeral_position3", out.ephemeral_position3}
            }.dump();
            node.payload_is_json = true;
        } else if (!out.ephemeral_position3.empty()) {
            node.artifact_payload = "--- POSISI 3 (EPHEMERAL) ---\n" + out.ephemeral_position3;
        }

        out.log_node_id = logger_->log_node(node);
    }

    return out;
}

void ContextAssembler::append_clean_turn(const WorkingTurn& turn) {
    WorkingTurn copy = turn;
    if (copy.estimated_tokens <= 0) {
        copy.estimated_tokens = estimate_tokens(copy.content);
    }
    working_.push_back(std::move(copy));
}

void ContextAssembler::restore_working_memory(const std::vector<WorkingTurn>& turns) {
    working_.clear();
    for (const auto& t : turns) append_clean_turn(t);
}

void ContextAssembler::clear_working_memory() {
    working_.clear();
}

int32_t ContextAssembler::working_tokens() const noexcept {
    int32_t total = 0;
    for (const auto& t : working_) total += t.estimated_tokens;
    return total;
}

bool ContextAssembler::needs_consolidation_pressure() const noexcept {
    return working_tokens() >= budget_.working_memory_trigger_tokens;
}

std::vector<WorkingTurn> ContextAssembler::peek_oldest_block(size_t max_turns) const {
    const size_t n = std::min(max_turns, working_.size());
    return std::vector<WorkingTurn>(working_.begin(), working_.begin() + static_cast<std::ptrdiff_t>(n));
}

void ContextAssembler::drop_turns_up_to(int64_t turn_id) {
    size_t dropped = 0;
    while (!working_.empty() && working_.front().turn_id <= turn_id) {
        working_.pop_front();
        ++dropped;
    }
    if (dropped > 0 && logger_ && logger_->enabled()) {
        logger_->log(LogTag::Context,
                     "block_sliding_window: dropped=" + std::to_string(dropped) +
                     " up_to_turn=" + std::to_string(turn_id) +
                     " remaining_working_tok=" + std::to_string(working_tokens()));
    }
}

} // namespace simulacrum::agent
