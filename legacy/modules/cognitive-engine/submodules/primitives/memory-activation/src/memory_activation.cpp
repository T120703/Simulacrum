#include <cognitive/memory_activation/memory_activation.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <sstream>
#include <unordered_set>

namespace simulacrum::cognitive {
namespace {

std::string ascii_lower(const std::string& value) {
    std::string out = value;
    for (char& ch : out) {
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 'A' && c <= 'Z') ch = static_cast<char>(c + ('a' - 'A'));
    }
    return out;
}

std::string trim_ws(const std::string& value) {
    std::size_t first = 0, last = value.size();
    while (first < last && std::isspace(static_cast<unsigned char>(value[first]))) ++first;
    while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1]))) --last;
    return value.substr(first, last - first);
}

std::vector<std::string> tokenize_words(const std::string& value) {
    std::vector<std::string> result;
    std::string word;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c >= 0x80 || c == '_' || c == '-') {
            word.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
        } else if (!word.empty()) {
            result.push_back(std::move(word));
            word.clear();
        }
    }
    if (!word.empty()) result.push_back(std::move(word));
    return result;
}

bool contains_icase(const std::string& haystack, const std::string& needle) {
    return !needle.empty() && ascii_lower(haystack).find(ascii_lower(needle)) != std::string::npos;
}

std::vector<std::string> extract_query_identifiers(const std::string& query) {
    static const std::unordered_set<std::string> ignore_cap = {
        "apa", "apakah", "siapa", "kapan", "dimana", "kenapa", "mengapa", "bagaimana", "berapa",
        "what", "which", "who", "when", "where", "why", "how", "should", "does", "do", "is", "are"
    };
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    std::string raw_token;
    std::size_t word_index = 0;

    const auto flush = [&]() {
        if (raw_token.empty()) return;
        bool has_digit = false;
        int upper_count = 0;
        int alpha_count = 0;
        for (const unsigned char c : raw_token) {
            if (std::isdigit(c)) has_digit = true;
            if (std::isalpha(c)) {
                ++alpha_count;
                if (std::isupper(c)) ++upper_count;
            }
        }
        const auto normalized = ascii_lower(raw_token);
        const bool acronym = alpha_count >= 2 && upper_count >= 2;
        const bool mid_sentence_cap = word_index > 0 && raw_token.size() >= 3 &&
            std::isupper(static_cast<unsigned char>(raw_token.front()));
        if ((has_digit || acronym || mid_sentence_cap) && !ignore_cap.count(normalized) &&
            seen.insert(normalized).second) {
            out.push_back(normalized);
        }
        ++word_index;
        raw_token.clear();
    };

    for (const unsigned char c : query) {
        if (std::isalnum(c) || c == '-' || c == '_') raw_token.push_back(static_cast<char>(c));
        else flush();
    }
    flush();
    return out;
}

double salient_term_coverage(const std::string& query,
                             const std::unordered_set<std::string>& corpus_tokens) {
    const auto normalized_query = RecallInstructionCompiler::normalize_keywords(query);
    std::unordered_set<std::string> salient_terms;
    for (const auto& word : tokenize_words(normalized_query)) salient_terms.insert(word);
    if (salient_terms.empty()) return 0.0;
    std::size_t matched = 0;
    for (const auto& term : salient_terms) {
        if (corpus_tokens.count(term)) ++matched;
    }
    return static_cast<double>(matched) / static_cast<double>(salient_terms.size());
}

std::int64_t updated_ms(const MemoryActivationCandidate& candidate) {
    if (candidate.updated_at_ms > 0) return candidate.updated_at_ms;
    const auto since_epoch = candidate.timestamp.time_since_epoch();
    if (since_epoch.count() <= 0) return 0;
    return std::chrono::duration_cast<std::chrono::milliseconds>(since_epoch).count();
}

std::string storage_group(const MemoryActivationCandidate& candidate) {
    if (!candidate.storage_group.empty()) return ascii_lower(candidate.storage_group);
    return candidate.tags.empty() ? std::string{} : ascii_lower(candidate.tags.front());
}

} // namespace

const char* recall_operation_kind_name(RecallOperationKind kind) {
    switch (kind) {
        case RecallOperationKind::Recall: return "recall";
        case RecallOperationKind::Understand: return "understand";
        case RecallOperationKind::Answer: return "answer";
        case RecallOperationKind::Verify: return "verify";
        case RecallOperationKind::Plan: return "plan";
        case RecallOperationKind::Anticipate: return "anticipate";
        case RecallOperationKind::Execute: return "execute";
        case RecallOperationKind::Diagnose: return "diagnose";
        case RecallOperationKind::Reflect: return "reflect";
        case RecallOperationKind::Associate: return "associate";
    }
    return "recall";
}

RecallOperationKind parse_recall_operation_kind(const std::string& text) {
    const auto value = ascii_lower(trim_ws(text));
    if (value == "understand") return RecallOperationKind::Understand;
    if (value == "answer" || value == "chat") return RecallOperationKind::Answer;
    if (value == "verify" || value == "check") return RecallOperationKind::Verify;
    if (value == "plan" || value == "planning") return RecallOperationKind::Plan;
    if (value == "anticipate" || value == "risk") return RecallOperationKind::Anticipate;
    if (value == "execute" || value == "tool") return RecallOperationKind::Execute;
    if (value == "diagnose" || value == "debug") return RecallOperationKind::Diagnose;
    if (value == "reflect" || value == "reflection") return RecallOperationKind::Reflect;
    if (value == "associate" || value == "graph") return RecallOperationKind::Associate;
    return RecallOperationKind::Recall;
}

const char* grounding_status_name(GroundingStatus status) {
    switch (status) {
        case GroundingStatus::Grounded: return "grounded";
        case GroundingStatus::Empty: return "empty";
        case GroundingStatus::Insufficient: return "insufficient";
        case GroundingStatus::HypothesisOnly: return "hypothesis_only";
        case GroundingStatus::ConflictDetected: return "conflict_detected";
        case GroundingStatus::MandatoryBlocked: return "mandatory_blocked";
    }
    return "empty";
}

std::vector<MemoryActivationCandidate> IMemoryActivationBackend::fetch_mandatory(const CompiledRetrievalPlan&) { return {}; }
std::vector<MemoryActivationCandidate> IMemoryActivationBackend::search_semantic(
        const CompiledRetrievalPlan& plan, const std::string& override_query) {
    auto operation = plan.recall;
    if (!override_query.empty()) operation.query = override_query;
    return retrieve(operation, RetrievalPolicy{plan.request.limit, 0.0, 0.0});
}
std::vector<MemoryActivationCandidate> IMemoryActivationBackend::traverse_associations(
        const CompiledRetrievalPlan&, const std::vector<std::string>&) { return {}; }
std::vector<MemoryActivationCandidate> IMemoryActivationBackend::fetch_by_ids(const std::vector<std::string>&) { return {}; }
std::vector<MemoryActivationCandidate> IMemoryActivationBackend::retrieve(const RecallOperation&, const RetrievalPolicy&) { return {}; }

RecallInstructionCompiler::RecallInstructionCompiler(MemoryActivationConfig cfg) : cfg_(std::move(cfg)) {}
void RecallInstructionCompiler::configure(const MemoryActivationConfig& cfg) { cfg_ = cfg; }

std::string RecallInstructionCompiler::normalize_keywords(const std::string& raw) {
    static const std::unordered_set<std::string> stop = {
        "apa","apakah","siapa","kapan","dimana","kenapa","mengapa","bagaimana","tolong","coba","mohon",
        "yang","dan","atau","di","ke","dari","untuk","pada","dengan","tentang","ini","itu","saya","aku",
        "kamu","kita","the","is","are","was","were","what","how","why","who","when","where","please","about","find"
    };
    std::ostringstream out;
    bool first = true;
    for (const auto& word : tokenize_words(raw)) {
        if (word.size() < 2 || stop.count(word)) continue;
        if (!first) out << ' ';
        out << word;
        first = false;
    }
    const auto result = out.str();
    return result.empty() ? trim_ws(raw) : result;
}

std::string RecallInstructionCompiler::task_prefix_for(RecallOperationKind kind) {
    switch (kind) {
        case RecallOperationKind::Verify:
            return "task: fact checking | query: ";
        case RecallOperationKind::Answer:
            return "task: question answering | query: ";
        default:
            return "task: search result | query: ";
    }
}

std::optional<RecallOperation> RecallInstructionCompiler::compile(
        const std::string& intention, const std::string& query, std::size_t limit) const {
    if (intention.empty() || query.empty() || limit == 0) return std::nullopt;
    return RecallOperation{intention, query, tokenize_words(query), limit, parse_recall_operation_kind(intention)};
}

CompiledRetrievalPlan RecallInstructionCompiler::compile(const MemoryActivationRequest& request) const {
    CompiledRetrievalPlan plan;
    plan.request = request;
    const auto kind = request.operation.value_or(parse_recall_operation_kind(request.intention));
    const auto query = trim_ws(request.query);
    const auto limit = request.limit ? request.limit : cfg_.max_results;
    plan.recall = {request.intention, query, tokenize_words(query), limit, kind};
    plan.mandatory_ids = request.mandatory_ids;
    plan.semantic_terms = plan.recall.terms;
    plan.activation_threshold = cfg_.activation_threshold;
    plan.max_graph_depth = cfg_.max_graph_depth;
    plan.max_graph_nodes = cfg_.max_graph_nodes;
    plan.fetch_mandatory = cfg_.grounding.mandatory_instruction_loading;
    plan.include_conflicts = cfg_.grounding.validate_conflicts;
    plan.validate_supersede = cfg_.grounding.validate_memory_lifecycle;
    if (request.tier == "planner") plan.token_budget = cfg_.context_budget.planner;
    else if (request.tier == "tool") {
        plan.token_budget = cfg_.context_budget.tool;
        plan.max_graph_depth = std::min(plan.max_graph_depth, 1);
        plan.max_graph_nodes = std::min<std::size_t>(plan.max_graph_nodes, 12);
    } else plan.token_budget = cfg_.context_budget.chat;

    switch (kind) {
        case RecallOperationKind::Recall:
            plan.preferred_kinds = {"fact","preference","decision","state"};
            plan.target_storage_groups = plan.preferred_kinds;
            plan.graph_relations = {"related_to","supports"}; break;
        case RecallOperationKind::Understand:
            plan.preferred_kinds = {"fact","state","decision","preference","episode"};
            plan.target_storage_groups = {"fact","state","decision","preference","doc_anchor"};
            plan.graph_relations = {"origin_episode","supported_by_episode","related_to"}; break;
        case RecallOperationKind::Answer:
            plan.preferred_kinds = {"fact","decision","preference","doc_anchor","state"};
            plan.target_storage_groups = plan.preferred_kinds;
            plan.graph_relations = {"supports","contradicts","origin_episode"}; break;
        case RecallOperationKind::Verify:
            plan.preferred_kinds = {"fact","decision","doc_anchor","state"};
            plan.target_storage_groups = plan.preferred_kinds;
            plan.graph_relations = {"contradicts","supports","origin_episode","supported_by_episode","supersedes"};
            plan.include_conflicts = plan.validate_supersede = true; break;
        case RecallOperationKind::Plan:
            plan.preferred_kinds = {"plan","procedure","decision","instruction","experience_anchor"};
            plan.target_storage_groups = {"plan","procedure","decision","instruction","experience_anchor","fact"};
            plan.graph_relations = {"depends_on","supports","related_to","origin_episode"}; break;
        case RecallOperationKind::Anticipate:
            plan.preferred_kinds = {"experience_anchor","state","procedure","decision"};
            plan.target_storage_groups = {"experience_anchor","state","procedure","decision","fact"};
            plan.graph_relations = {"contradicts","depends_on","origin_episode"}; break;
        case RecallOperationKind::Execute:
            plan.preferred_kinds = {"instruction","procedure","decision","fact"};
            plan.target_storage_groups = plan.preferred_kinds;
            plan.graph_relations = {"depends_on","supports"}; break;
        case RecallOperationKind::Diagnose:
            plan.preferred_kinds = {"experience_anchor","procedure","state","fact"};
            plan.target_storage_groups = {"experience_anchor","procedure","state","fact","decision"};
            plan.graph_relations = {"origin_episode","supported_by_episode","contradicts","depends_on"}; break;
        case RecallOperationKind::Reflect:
            plan.preferred_kinds = {"experience_anchor","episode","state","procedure"};
            plan.target_storage_groups = {"experience_anchor","state","procedure","decision","fact"};
            plan.graph_relations = {"origin_episode","supported_by_episode","prev_episode","related_to"}; break;
        case RecallOperationKind::Associate:
            plan.preferred_kinds = {"fact","decision","procedure","doc_anchor","experience_anchor"};
            plan.graph_relations = {"related_to","depends_on","supports","contradicts","origin_episode"}; break;
    }

    const auto mode = request.compile_mode == QueryCompileMode::Default ? cfg_.compile_mode : request.compile_mode;
    switch (mode) {
        case QueryCompileMode::KeywordOnly:
            plan.compiled_query = normalize_keywords(query);
            plan.use_graph = false; plan.fetch_mandatory = false; plan.target_storage_groups.clear(); break;
        case QueryCompileMode::NaturalLanguage:
            plan.compiled_query = query; plan.use_graph = false; break;
        case QueryCompileMode::InstructionDriven:
            plan.embedding_task_prefix = task_prefix_for(kind);
            plan.compiled_query = cfg_.instruction_driven ? plan.embedding_task_prefix + query : query;
            plan.use_graph = false; break;
        case QueryCompileMode::InstructionPlusGraph:
            plan.embedding_task_prefix = task_prefix_for(kind);
            plan.compiled_query = cfg_.instruction_driven ? plan.embedding_task_prefix + query : query;
            plan.use_graph = true; break;
        default: break;
    }
    return plan;
}

bool ActivationScorer::is_active_lifecycle(const std::string& status) {
    return status.empty() || status == "active" || status == "active_surface" || status == "active_deep";
}
std::int32_t ActivationScorer::estimate_tokens(const std::string& text) {
    return text.empty() ? 0 : static_cast<std::int32_t>((text.size() + 3) / 4) + 2;
}

ActivationScoreBreakdown ActivationScorer::score_breakdown(
        const MemoryActivationCandidate& candidate, const CompiledRetrievalPlan& plan,
        const MemoryActivationConfig& cfg, std::chrono::system_clock::time_point now) const noexcept {
    ActivationScoreBreakdown score;
    if (std::isfinite(candidate.relevance))
        score.semantic = std::clamp(candidate.relevance, 0.0, 1.0);
    const auto& req = plan.request;
    const bool referenced = std::find(req.context_refs.begin(), req.context_refs.end(), candidate.id) != req.context_refs.end();
    if (referenced || (!req.topic_id.empty() && req.topic_id == candidate.topic_id)) score.contextual = 1.0;
    else if (!req.domain.empty() && req.domain == candidate.domain) score.contextual = 0.70;
    else if (candidate.scope == "global") score.contextual = 0.45;
    else score.contextual = (req.topic_id.empty() && req.domain.empty()) ? 0.50 : 0.15;

    score.cognitive_demand = 0.35;
    const auto group = storage_group(candidate);
    for (std::size_t i = 0; i < plan.preferred_kinds.size(); ++i) {
        if (ascii_lower(plan.preferred_kinds[i]) == group) {
            score.cognitive_demand = std::max(0.55, 1.0 - 0.12 * static_cast<double>(i));
            break;
        }
    }
    if (candidate.is_mandatory) score.cognitive_demand = 1.0;

    if (std::find(req.anchor_ids.begin(), req.anchor_ids.end(), candidate.id) != req.anchor_ids.end()) score.association = 1.0;
    else if (candidate.graph_hop_depth > 0)
        score.association = std::clamp(1.0 / (1.0 + 0.5 * static_cast<double>(candidate.graph_hop_depth - 1)), 0.25, 1.0);
    else if (!candidate.anchor_sources.empty()) score.association = 0.75;

    const auto ts = updated_ms(candidate);
    if (ts > 0) {
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        if (now_ms >= ts) {
            const double days = static_cast<double>(now_ms - ts) / 86400000.0;
            score.temporal = 1.0 / (1.0 + days / 7.0);
        } else score.temporal = 0.5;
    } else score.temporal = 0.5;

    const auto& w = cfg.weights;
    const double sum = w.semantic + w.contextual + w.cognitive_demand + w.association + w.temporal;
    const double norm = sum > 1e-9 ? sum : 1.0;
    if (candidate.is_mandatory) {
        score.total = 1.0;
    } else {
        const double modulation = (w.semantic + w.contextual * score.contextual +
            w.cognitive_demand * score.cognitive_demand + w.association * score.association +
            w.temporal * score.temporal) / norm;
        score.total = std::clamp(score.semantic * modulation, 0.0, 1.0);
    }
    return score;
}

double ActivationScorer::score(const MemoryActivationCandidate& candidate, const MemoryActivationConfig& cfg,
        std::chrono::system_clock::time_point now) const noexcept {
    CompiledRetrievalPlan plan;
    const auto result = score_breakdown(candidate, plan, cfg, now).total;
    return result >= cfg.min_score ? result : 0.0;
}
double ActivationScorer::score(const MemoryActivationCandidate& candidate, const RetrievalPolicy& policy,
        std::chrono::system_clock::time_point now) const noexcept {
    MemoryActivationConfig cfg;
    cfg.min_score = policy.min_score;
    cfg.weights = {1.0 - policy.recency_weight, 0.0, 0.0, 0.0, policy.recency_weight};
    return score(candidate, cfg, now);
}

std::string MemoryActivationFrame::render() const {
    std::ostringstream out;
    bool mandatory_header = false, memory_header = false;
    for (const auto& item : memories) {
        const auto& m = item.memory;
        if (m.is_mandatory || item.channel == RetrievalChannel::Mandatory || item.channel == RetrievalChannel::ById) {
            if (!mandatory_header) { out << "[INSTRUKSI WAJIB]\n"; mandatory_header = true; }
            out << "- [" << m.id << "] " << (m.rendered_line.empty() ? m.content : m.rendered_line) << '\n';
        } else {
            if (!memory_header) { out << "[MEMORI AKTIF]\n"; memory_header = true; }
            out << "- [" << m.id;
            if (!m.storage_group.empty()) out << " | " << m.storage_group;
            if (!m.epistemic.empty()) out << " | " << m.epistemic;
            if (m.has_conflict) out << " | !KONFLIK";
            out << "] " << (m.rendered_line.empty() ? m.content : m.rendered_line) << '\n';
        }
    }
    return out.str();
}

GroundingValidator::GroundingValidator(GroundingPolicyConfig cfg) : cfg_(cfg) {}
void GroundingValidator::configure(const GroundingPolicyConfig& cfg) { cfg_ = cfg; }
GroundingAssessment GroundingValidator::evaluate(const MemoryActivationFrame& frame, const std::string& action_hint) const {
    GroundingAssessment out;
    const auto hint = ascii_lower(action_hint);
    auto inspect = [&](const ActivatedMemory& item, bool active) {
        const auto& m = item.memory;
        const bool mandatory = m.is_mandatory || item.channel == RetrievalChannel::Mandatory || item.channel == RetrievalChannel::ById;
        if (mandatory) {
            out.mandatory_memory_ids.push_back(m.id);
            if (m.blocks_action) {
                bool applies = m.applies_to_actions.empty();
                for (const auto& action : m.applies_to_actions) {
                    const auto normalized = ascii_lower(action);
                    if (normalized == "*" || (!hint.empty() && hint.find(normalized) != std::string::npos)) { applies = true; break; }
                }
                if (applies) {
                    out.blocked_by_instruction = true;
                    out.blocking_reasons.push_back(m.content.empty() ? m.rendered_line : m.content);
                }
            }
            return;
        }
        if (!active) return;
        if (m.has_conflict) { out.has_unresolved_conflict = true; out.conflict_memory_ids.push_back(m.id); }
        if (m.epistemic == "hypothesis") out.hypothesis_memory_ids.push_back(m.id);
        else if (m.epistemic != "none") out.verified_memory_ids.push_back(m.id);
    };
    for (const auto& item : frame.memories) inspect(item, true);
    // Blocking directives remain enforceable even when context-token pressure left them primed.
    for (const auto& item : frame.primed_memories) inspect(item, false);
    const bool verified = !out.verified_memory_ids.empty();
    const bool hypothesis = !out.hypothesis_memory_ids.empty();
    if (out.blocked_by_instruction) {
        out.status = GroundingStatus::MandatoryBlocked; out.valid = false; out.can_answer_factually = false;
        out.must_state_unknown = false; out.reason = "Aksi diblokir oleh instruksi wajib."; return out;
    }
    if (!verified && !hypothesis) {
        out.status = frame.primed_memories.empty() ? GroundingStatus::Empty : GroundingStatus::Insufficient;
        out.needs_additional_recall = !frame.primed_memories.empty();
        out.valid = cfg_.allow_parametric_factual_answers;
        out.can_answer_factually = cfg_.allow_parametric_factual_answers;
        out.must_state_unknown = cfg_.memory_first && !cfg_.allow_parametric_factual_answers;
        out.reason = out.needs_additional_recall ? "Kandidat memori belum mencapai ambang aktivasi." : "Tidak ada memori aktif yang relevan.";
        return out;
    }

    if (cfg_.memory_first && !cfg_.allow_parametric_factual_answers && !frame.query.empty()) {
        std::string corpus_blob;
        for (const auto& item : frame.memories) {
            if (item.memory.is_mandatory || item.channel == RetrievalChannel::Mandatory) continue;
            corpus_blob.push_back(' ');
            corpus_blob += ascii_lower(item.memory.content);
            corpus_blob.push_back(' ');
            corpus_blob += ascii_lower(item.memory.rendered_line);
        }
        std::unordered_set<std::string> corpus_tokens;
        for (const auto& token : tokenize_words(corpus_blob)) corpus_tokens.insert(token);

        const auto identifiers = extract_query_identifiers(frame.query);
        if (!identifiers.empty()) {
            std::size_t matched = 0;
            for (const auto& identifier : identifiers) {
                if (corpus_tokens.count(identifier)) ++matched;
            }
            const double coverage = static_cast<double>(matched) /
                static_cast<double>(identifiers.size());
            const double minimum_coverage = std::isfinite(cfg_.min_identifier_coverage)
                ? std::clamp(cfg_.min_identifier_coverage, 0.0, 1.0) : 0.50;
            if (coverage < minimum_coverage) {
                out.status = GroundingStatus::Insufficient;
                out.valid = false;
                out.can_answer_factually = false;
                out.must_state_unknown = true;
                out.needs_additional_recall = true;
                out.reason = "Cakupan identifier spesifik pada memori aktif tidak memadai.";
                return out;
            }
        } else if (frame.background_median_score > 0.0 &&
                   frame.peak_separation < std::max(0.0, cfg_.min_peak_separation) &&
                   salient_term_coverage(frame.query, corpus_tokens) < 0.25) {
            out.status = GroundingStatus::Insufficient;
            out.valid = false;
            out.can_answer_factually = false;
            out.must_state_unknown = true;
            out.needs_additional_recall = true;
            out.reason = "Skor memori aktif tidak menonjol di atas noise latar belakang.";
            return out;
        }
    }

    if (out.has_unresolved_conflict && cfg_.validate_conflicts) {
        out.status = GroundingStatus::ConflictDetected; out.valid = verified;
        out.can_answer_factually = verified; out.must_state_unknown = !verified;
        out.reason = "Terdapat konflik memori yang harus dievaluasi."; return out;
    }
    if (!verified && hypothesis) {
        out.status = GroundingStatus::HypothesisOnly; out.valid = false; out.has_hypothesis_only = true;
        out.can_answer_factually = false; out.must_state_unknown = false;
        out.reason = "Bukti aktif masih berstatus hipotesis."; return out;
    }
    out.status = GroundingStatus::Grounded; out.valid = true; out.can_answer_factually = true;
    out.must_state_unknown = false; out.reason = "Ter-grounding oleh memori terverifikasi.";
    return out;
}
GroundingAssessment GroundingValidator::validate(const MemoryActivationFrame& frame, const std::string& response) const {
    auto result = evaluate(frame);
    std::unordered_set<std::string> evidence;
    for (const auto& item : frame.memories) {
        for (const auto& word : tokenize_words(item.memory.content)) evidence.insert(word);
        for (const auto& word : tokenize_words(item.memory.rendered_line)) evidence.insert(word);
    }
    for (const auto& word : tokenize_words(response)) if (!evidence.count(word)) result.unsupported_claims.push_back(word);
    if (!result.unsupported_claims.empty()) { result.valid = false; result.reason = "response includes unsupported terms"; }
    return result;
}

MemoryActivationEngine::MemoryActivationEngine(IMemoryActivationBackend& backend)
    : MemoryActivationEngine(MemoryActivationConfig{}, backend) {}
MemoryActivationEngine::MemoryActivationEngine(MemoryActivationConfig cfg, IMemoryActivationBackend& backend)
    : config_(std::move(cfg)), raw_backend_(&backend) {}
MemoryActivationEngine::MemoryActivationEngine(MemoryActivationConfig cfg, IMemoryActivationBackend::Ptr backend,
        ActivationLogSink sink) : config_(std::move(cfg)), owned_backend_(std::move(backend)), log_sink_(std::move(sink)) {}
void MemoryActivationEngine::configure(const MemoryActivationConfig& cfg, IMemoryActivationBackend::Ptr backend,
        ActivationLogSink sink) {
    std::lock_guard<std::mutex> lock(mtx_);
    config_ = cfg;
    if (backend) { owned_backend_ = std::move(backend); raw_backend_ = nullptr; }
    if (sink) log_sink_ = std::move(sink);
}
void MemoryActivationEngine::set_backend(IMemoryActivationBackend::Ptr backend) {
    std::lock_guard<std::mutex> lock(mtx_); owned_backend_ = std::move(backend); raw_backend_ = nullptr;
}
bool MemoryActivationEngine::has_backend() const noexcept { return active_backend() != nullptr; }
IMemoryActivationBackend* MemoryActivationEngine::active_backend() const noexcept { return owned_backend_ ? owned_backend_.get() : raw_backend_; }
std::string MemoryActivationEngine::frame_key_for_intention(std::int64_t id) { return "I#" + std::to_string(id); }
std::string MemoryActivationEngine::resolve_frame_id(const MemoryActivationRequest& req) const {
    if (!req.frame_id.empty()) return req.frame_id;
    if (req.intention_id > 0) return frame_key_for_intention(req.intention_id);
    return req.intention + ":" + req.query;
}
void MemoryActivationEngine::emit_log(const std::string& summary, const std::string& detail) const {
    if (log_sink_) log_sink_("MEM_ACT", summary, detail);
}

MemoryActivationFrame MemoryActivationEngine::activate(const MemoryActivationRequest& req) {
    const auto query = trim_ws(req.query);
    MemoryActivationConfig cfg = config_;
    RecallInstructionCompiler compiler(cfg);
    auto plan = compiler.compile(req);
    MemoryActivationFrame frame;
    frame.id = resolve_frame_id(req); frame.intention_id = req.intention_id;
    frame.intention = req.intention; frame.query = query; frame.action_hint = req.action_hint; frame.tier = req.tier;
    frame.operation = plan.recall.kind;
    frame.anchor_ids = req.anchor_ids;
    frame.created_at = req.now_ms > 0
        ? std::chrono::system_clock::time_point{std::chrono::milliseconds{req.now_ms}}
        : std::chrono::system_clock::now();
    frame.token_budget = plan.token_budget;
    if ((!cfg.enabled) || (query.empty() && req.mandatory_ids.empty() && req.anchor_ids.empty())) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = frames_.find(frame.id); frame.generation = it == frames_.end() ? 1 : it->second.generation + 1;
        frames_[frame.id] = frame; last_frame_ = frame; return frame;
    }
    auto* backend = active_backend();
    if (!backend || !backend->is_available()) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = frames_.find(frame.id); frame.generation = it == frames_.end() ? 1 : it->second.generation + 1;
        frames_[frame.id] = frame; last_frame_ = frame; return frame;
    }

    std::unordered_map<std::string, ActivatedMemory> candidates;
    const double semantic_gate = std::clamp(cfg.min_semantic_gate, 0.0, 1.0);
    std::unordered_set<std::string> semantic_candidate_ids;
    std::unordered_map<std::string, double> association_score_caps;
    auto merge = [&](MemoryActivationCandidate c, RetrievalChannel channel) {
        if (c.id.empty()) return;
        if (cfg.grounding.validate_memory_lifecycle && !ActivationScorer::is_active_lifecycle(c.lifecycle_status)) return;
        if (channel == RetrievalChannel::Mandatory ||
            std::find(req.mandatory_ids.begin(), req.mandatory_ids.end(), c.id) != req.mandatory_ids.end()) c.is_mandatory = true;
        const auto bd = ActivationScorer{}.score_breakdown(c, plan, cfg, frame.created_at);
        auto it = candidates.find(c.id);
        if (it == candidates.end()) {
            const auto id = c.id;
            candidates.emplace(id, ActivatedMemory{std::move(c), bd.total, channel, MemoryItemState::Dormant, bd});
            return;
        }
        auto& old = it->second;
        old.memory.is_mandatory |= c.is_mandatory;
        old.memory.blocks_action |= c.blocks_action;
        old.memory.has_conflict |= c.has_conflict;
        old.memory.relevance = std::max(old.memory.relevance, c.relevance);
        if (channel == RetrievalChannel::Mandatory) old.channel = channel;
        if (old.memory.graph_hop_depth == 0 || (c.graph_hop_depth > 0 && c.graph_hop_depth < old.memory.graph_hop_depth))
            old.memory.graph_hop_depth = c.graph_hop_depth;
        for (const auto& source : c.anchor_sources)
            if (std::find(old.memory.anchor_sources.begin(), old.memory.anchor_sources.end(), source) == old.memory.anchor_sources.end()) old.memory.anchor_sources.push_back(source);
        for (const auto& id : c.conflict_ids)
            if (std::find(old.memory.conflict_ids.begin(), old.memory.conflict_ids.end(), id) == old.memory.conflict_ids.end()) old.memory.conflict_ids.push_back(id);
        if (old.memory.content.empty()) old.memory.content = c.content;
        if (old.memory.rendered_line.empty()) old.memory.rendered_line = c.rendered_line;
        if (bd.total > old.score) { old.score = bd.total; old.breakdown = bd; }
        if (channel == RetrievalChannel::Association && old.channel == RetrievalChannel::Semantic) old.channel = channel;
    };

    if (plan.fetch_mandatory) for (auto& c : backend->fetch_mandatory(plan)) merge(std::move(c), RetrievalChannel::Mandatory);
    if (!req.mandatory_ids.empty()) for (auto& c : backend->fetch_by_ids(req.mandatory_ids)) merge(std::move(c), RetrievalChannel::ById);

    const int iterations = std::max(1, std::min(5, req.max_iterations > 0 ? req.max_iterations : cfg.max_recall_iterations));
    std::unordered_set<std::string> seen_queries;
    std::string active_query = plan.compiled_query.empty() ? query : plan.compiled_query;
    for (int i = 0; i < iterations && !active_query.empty(); ++i) {
        if (!seen_queries.insert(active_query).second) break;
        ++frame.iterations_used;
        auto hits = backend->search_semantic(plan, active_query);
        const bool no_hits = hits.empty();
        for (auto& c : hits) {
            if (!c.is_mandatory && std::isfinite(c.relevance) && c.relevance >= semantic_gate)
                semantic_candidate_ids.insert(c.id);
            merge(std::move(c), RetrievalChannel::Semantic);
        }
        double best_semantic = 0.0;
        for (const auto& entry : candidates) {
            const auto& candidate = entry.second.memory;
            if (!candidate.is_mandatory && std::isfinite(candidate.relevance))
                best_semantic = std::max(best_semantic, candidate.relevance);
        }
        // Recall again only for ambiguous, non-empty results. Strong evidence or
        // clearly weak/no evidence does not benefit from a topic-appended query.
        if (no_hits || best_semantic >= 0.55 || best_semantic < 0.30) break;
        std::string followup = query;
        std::size_t added = 0;
        for (const auto& entry : candidates) {
            const auto& c = entry.second.memory;
            if (c.is_mandatory || c.relevance < 0.35 || c.topic_id.empty() || followup.find(c.topic_id) != std::string::npos) continue;
            followup += " " + c.topic_id;
            if (++added >= 2) break;
        }
        if (followup == query) break;
        active_query = plan.embedding_task_prefix.empty() ? followup : plan.embedding_task_prefix + followup;
    }

    std::vector<double> semantic_scores;
    for (const auto& entry : candidates) {
        const auto& item = entry.second;
        if (!item.memory.is_mandatory && item.channel == RetrievalChannel::Semantic &&
            std::isfinite(item.memory.relevance)) {
            semantic_scores.push_back(item.memory.relevance);
        }
    }
    if (!semantic_scores.empty()) {
        std::sort(semantic_scores.begin(), semantic_scores.end(), std::greater<double>());
        frame.top_semantic_score = semantic_scores.front();
        const std::size_t tail_index = std::min(semantic_scores.size() - 1,
            std::max<std::size_t>(1, semantic_scores.size() / 2));
        frame.background_median_score = semantic_scores[tail_index];
        frame.peak_separation = std::max(0.0,
            frame.top_semantic_score - frame.background_median_score);
    }

    if (plan.use_graph) {
        std::vector<std::string> anchors = req.anchor_ids;
        std::unordered_set<std::string> seen(anchors.begin(), anchors.end());
        std::unordered_map<std::string, double> anchor_sim;
        std::unordered_map<std::string, double> anchor_score;
        for (const auto& id : req.anchor_ids) {
            // An explicit ID is a caller-provided anchor, not a semantic-search candidate.
            anchor_sim[id] = 1.0;
            anchor_score[id] = 1.0;
        }

        std::vector<std::pair<std::string, double>> semantic_anchors;
        for (const auto& entry : candidates) {
            const auto& candidate = entry.second.memory;
            if (!candidate.is_mandatory && semantic_candidate_ids.count(candidate.id) &&
                candidate.relevance >= semantic_gate)
                semantic_anchors.emplace_back(candidate.id, candidate.relevance);
        }
        std::sort(semantic_anchors.begin(), semantic_anchors.end(), [](const auto& lhs, const auto& rhs) {
            if (lhs.second != rhs.second) return lhs.second > rhs.second;
            return lhs.first < rhs.first;
        });
        for (const auto& [id, similarity] : semantic_anchors) {
            if (anchors.size() >= 6) break;
            if (!seen.insert(id).second) continue;
            anchors.push_back(id);
            anchor_sim[id] = similarity;
            const auto& candidate = candidates.at(id).memory;
            anchor_score[id] = ActivationScorer{}.score_breakdown(candidate, plan, cfg, frame.created_at).total;
        }

        frame.anchor_ids = anchors;
        if (!anchors.empty()) {
            auto associated = backend->traverse_associations(plan, anchors);
            std::stable_sort(associated.begin(), associated.end(), [](const auto& lhs, const auto& rhs) {
                if (lhs.graph_hop_depth != rhs.graph_hop_depth)
                    return lhs.graph_hop_depth < rhs.graph_hop_depth;
                return lhs.id < rhs.id;
            });
            for (auto& candidate : associated) {
                double parent_similarity = 0.0;
                double parent_activation_score = 0.0;
                for (const auto& source : candidate.anchor_sources) {
                    const auto similarity = anchor_sim.find(source);
                    const auto score = anchor_score.find(source);
                    if (similarity == anchor_sim.end() || score == anchor_score.end()) continue;
                    if (similarity->second > parent_similarity) {
                        parent_similarity = similarity->second;
                        parent_activation_score = score->second;
                    }
                }
                if (parent_similarity <= 0.0) continue;

                const double decay = candidate.has_conflict ? 0.94
                    : (candidate.graph_hop_depth <= 1 ? 0.90 : 0.80);
                candidate.relevance = parent_similarity * decay;
                const double score_cap = parent_activation_score * decay;
                if (!semantic_candidate_ids.count(candidate.id)) {
                    auto& cap = association_score_caps[candidate.id];
                    cap = std::max(cap, score_cap);
                }
                const std::string associated_id = candidate.id;
                merge(std::move(candidate), RetrievalChannel::Association);
                const auto merged = candidates.find(associated_id);
                if (merged != candidates.end()) {
                    anchor_sim[associated_id] = merged->second.memory.relevance;
                    const auto raw_score = ActivationScorer{}.score_breakdown(
                        merged->second.memory, plan, cfg, frame.created_at).total;
                    const auto cap = association_score_caps.find(associated_id);
                    anchor_score[associated_id] = cap == association_score_caps.end()
                        ? raw_score : std::min(raw_score, cap->second);
                }
            }
        }
    }

    std::vector<ActivatedMemory> ranked;
    ranked.reserve(candidates.size());
    for (auto& entry : candidates) {
        auto& item = entry.second;
        if (item.memory.estimated_tokens <= 0) {
            const auto& text = item.memory.rendered_line.empty() ? item.memory.content : item.memory.rendered_line;
            item.memory.estimated_tokens = ActivationScorer::estimate_tokens(text);
        }
        if (item.memory.is_mandatory && !item.memory.applies_to_actions.empty()) {
            bool is_global_rule = false;
            bool match_action = false;
            for (const auto& action : item.memory.applies_to_actions) {
                if (action == "*") {
                    is_global_rule = true;
                    break;
                }
                if (!req.action_hint.empty() &&
                    (contains_icase(req.action_hint, action) || contains_icase(action, req.action_hint))) {
                    match_action = true;
                    break;
                }
            }
            if (!is_global_rule && !match_action) continue;
        }
        item.breakdown = ActivationScorer{}.score_breakdown(item.memory, plan, cfg, frame.created_at);
        item.score = item.breakdown.total;
        if (!semantic_candidate_ids.count(item.memory.id)) {
            const auto cap = association_score_caps.find(item.memory.id);
            if (cap != association_score_caps.end()) item.score = std::min(item.score, cap->second);
        }
        item.breakdown.total = item.score;
        ranked.push_back(std::move(item));
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        if (a.memory.is_mandatory != b.memory.is_mandatory) return a.memory.is_mandatory;
        if (std::abs(a.score - b.score) > 1e-8) return a.score > b.score;
        return a.memory.id < b.memory.id;
    });
    const auto hard_cap = std::min(cfg.max_results, req.limit ? req.limit : cfg.max_results);
    std::size_t selected = 0;
    double top_active_semantic_score = -1.0;
    const double relative_dropoff_margin = std::isfinite(cfg.relative_dropoff_margin)
        ? std::clamp(cfg.relative_dropoff_margin, 0.0, 1.0) : 0.09;
    for (auto& item : ranked) {
        const auto cost = static_cast<std::size_t>(std::max<std::int32_t>(1, item.memory.estimated_tokens));
        if (item.memory.is_mandatory || item.channel == RetrievalChannel::Mandatory || item.channel == RetrievalChannel::ById) {
            if (frame.tokens_used + cost <= frame.token_budget || frame.tokens_used == 0) {
                item.item_state = MemoryItemState::Active; frame.tokens_used += cost;
                frame.mandatory_ids.push_back(item.memory.id);
                frame.version_stamps[item.memory.id] = updated_ms(item.memory);
                frame.memories.push_back(std::move(item));
            } else { item.item_state = MemoryItemState::Primed; frame.primed_memories.push_back(std::move(item)); }
        } else {
            const bool semantic_candidate = semantic_candidate_ids.count(item.memory.id) != 0;
            const bool association_candidate = item.channel == RetrievalChannel::Association;
            double activation_threshold = plan.activation_threshold;
            if (semantic_candidate) {
                if (item.memory.relevance < semantic_gate) continue;
                const bool passes_gate = item.score >= plan.activation_threshold;
                const bool within_dropoff = top_active_semantic_score < 0.0 ||
                    item.score >= top_active_semantic_score - relative_dropoff_margin;
                if (passes_gate && within_dropoff && selected < hard_cap &&
                    frame.tokens_used + cost <= frame.token_budget) {
                    if (top_active_semantic_score < 0.0) top_active_semantic_score = item.score;
                    item.item_state = MemoryItemState::Active;
                    frame.tokens_used += cost;
                    ++selected;
                    frame.version_stamps[item.memory.id] = updated_ms(item.memory);
                    frame.memories.push_back(std::move(item));
                } else if (item.score >= plan.activation_threshold * 0.75) {
                    item.item_state = MemoryItemState::Primed;
                    frame.primed_memories.push_back(std::move(item));
                }
                continue;
            }
            if (!association_candidate) continue;
            if (item.memory.relevance < semantic_gate * 0.78) continue;
            activation_threshold *= 0.90;
            if (item.score < activation_threshold) continue;

            if (selected < hard_cap && frame.tokens_used + cost <= frame.token_budget) {
                item.item_state = MemoryItemState::Active;
                frame.tokens_used += cost;
                ++selected;
                frame.version_stamps[item.memory.id] = updated_ms(item.memory);
                frame.memories.push_back(std::move(item));
            } else if (item.score >= activation_threshold) {
                item.item_state = MemoryItemState::Primed;
                frame.primed_memories.push_back(std::move(item));
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto previous = frames_.find(frame.id);
        frame.generation = previous == frames_.end() ? 1 : previous->second.generation + 1;
        frames_[frame.id] = frame; last_frame_ = frame;
    }
    emit_log("activate id=" + frame.id + " op=" + recall_operation_kind_name(frame.operation) +
             " active=" + std::to_string(frame.memories.size()) + " mandatory=" +
             std::to_string(frame.mandatory_ids.size()) + " tokens=" + std::to_string(frame.tokens_used) + "/" +
             std::to_string(frame.token_budget));
    return frame;
}

MemoryActivationFrame MemoryActivationEngine::activate(const std::string& intention, const std::string& query,
        const RetrievalPolicy& policy) {
    MemoryActivationRequest req;
    req.intention = intention; req.query = query; req.limit = policy.max_results;
    req.compile_mode = QueryCompileMode::NaturalLanguage;
    auto saved = config_;
    config_.activation_threshold = policy.min_score;
    config_.min_score = policy.min_score;
    config_.min_semantic_gate = policy.min_score;
    config_.weights = {1.0 - policy.recency_weight, 0.0, 0.0, 0.0, policy.recency_weight};
    auto frame = activate(req);
    config_ = saved;
    return frame;
}

bool MemoryActivationEngine::validate_frame_versions_locked(const MemoryActivationFrame& frame) const {
    auto* backend = active_backend();
    if (!backend || !backend->is_available() || frame.memories.empty()) return true;
    std::vector<std::string> ids;
    for (const auto& item : frame.memories) ids.push_back(item.memory.id);
    const auto fresh = backend->fetch_by_ids(ids);
    if (fresh.empty()) return true; // legacy backend may not support direct version lookup
    std::unordered_map<std::string, MemoryActivationCandidate> by_id;
    for (const auto& c : fresh) by_id[c.id] = c;
    for (const auto& id : ids) {
        const auto it = by_id.find(id);
        if (it == by_id.end()) return false;
        if (config_.grounding.validate_memory_lifecycle && !ActivationScorer::is_active_lifecycle(it->second.lifecycle_status)) return false;
        const auto stamp = frame.version_stamps.find(id);
        if (stamp != frame.version_stamps.end() && updated_ms(it->second) != stamp->second) return false;
    }
    return true;
}

MemoryActivationFrame MemoryActivationEngine::ensure_fresh_frame(const MemoryActivationRequest& req) {
    const auto id = resolve_frame_id(req);
    std::optional<MemoryActivationFrame> cached;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        const auto it = frames_.find(id);
        if (it != frames_.end()) cached = it->second;
    }
    if (cached && cached->state == ActivationState::Fresh && cached->query == trim_ws(req.query) &&
        cached->action_hint == req.action_hint && cached->tier == req.tier &&
        cached->operation == req.operation.value_or(parse_recall_operation_kind(req.intention)) &&
        std::chrono::system_clock::now() - cached->created_at <= config_.freshness_ttl &&
        (!config_.refresh_on_resume || validate_frame_versions_locked(*cached))) {
        std::lock_guard<std::mutex> lock(mtx_);
        const auto it = frames_.find(id);
        if (it != frames_.end() && it->second.generation == cached->generation) { last_frame_ = *cached; return *cached; }
    }
    return activate(req);
}

std::optional<MemoryActivationFrame> MemoryActivationEngine::get_frame(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mtx_);
    const auto it = frames_.find(id); return it == frames_.end() ? std::nullopt : std::optional<MemoryActivationFrame>(it->second);
}
std::optional<MemoryActivationFrame> MemoryActivationEngine::get_frame_for_intention(std::int64_t id) const { return get_frame(frame_key_for_intention(id)); }
void MemoryActivationEngine::mark_memory_changed(const std::string& id) {
    std::lock_guard<std::mutex> lock(mtx_);
    bool matched = false;
    for (auto& entry : frames_) {
        auto& frame = entry.second;
        if (frame.version_stamps.count(id) || std::any_of(frame.primed_memories.begin(), frame.primed_memories.end(), [&](const auto& item) { return item.memory.id == id; })) {
            frame.state = ActivationState::Stale;
            matched = true;
        }
    }
    if (last_frame_ && (last_frame_->version_stamps.count(id) || std::any_of(last_frame_->primed_memories.begin(), last_frame_->primed_memories.end(), [&](const auto& item) { return item.memory.id == id; }))) {
        last_frame_->state = ActivationState::Stale;
        matched = true;
    }
    // A newly added/changed record may become relevant to any intention frame.
    if (!matched) {
        for (auto& entry : frames_) entry.second.state = ActivationState::Stale;
        if (last_frame_) last_frame_->state = ActivationState::Stale;
    }
}
void MemoryActivationEngine::mark_all_stale() {
    std::lock_guard<std::mutex> lock(mtx_);
    for (auto& entry : frames_) entry.second.state = ActivationState::Stale;
    if (last_frame_) last_frame_->state = ActivationState::Stale;
}
void MemoryActivationEngine::release_frame(const std::string& id) {
    std::lock_guard<std::mutex> lock(mtx_);
    frames_.erase(id); if (last_frame_ && last_frame_->id == id) last_frame_.reset();
}
void MemoryActivationEngine::release_intention_frame(std::int64_t id) { if (id > 0) release_frame(frame_key_for_intention(id)); }
std::string MemoryActivationEngine::render_active_context(const std::string& id) const {
    const auto frame = get_frame(id); return frame && frame->state == ActivationState::Fresh ? frame->render() : std::string{};
}
void MemoryActivationEngine::clear() { std::lock_guard<std::mutex> lock(mtx_); frames_.clear(); last_frame_.reset(); }

} // namespace simulacrum::cognitive
