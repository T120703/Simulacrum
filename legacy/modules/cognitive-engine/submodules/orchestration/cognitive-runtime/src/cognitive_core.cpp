#include "cognitive/runtime/cognitive_core.hpp"
#include "cognitive/memory_activation/memory_activation.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace simulacrum::cognitive {
namespace cognitive_memory = ::simulacrum::cognitive;

namespace {

int64_t now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string build_worker_user_prompt(const GoalTask& goal, const std::vector<GoalStep>& recent_steps) {
    std::ostringstream oss;
    oss << "GOAL #" << goal.goal_id << ": " << goal.title << "\n";
    if (!goal.description.empty())      oss << "DESKRIPSI: " << goal.description << "\n";
    if (!goal.success_criteria.empty()) oss << "KRITERIA SUKSES: " << goal.success_criteria << "\n";
    oss << "KESULITAN: " << difficulty_class_name(goal.difficulty)
        << " | LANGKAH: " << goal.step_count << "/" << goal.max_steps
        << " | CABANG: " << goal.branch_count << "\n\n";

    oss << "RIWAYAT LANGKAH TERAKHIR:\n";
    if (recent_steps.empty()) {
        oss << "(belum ada langkah)\n";
    } else {
        for (const auto& s : recent_steps) {
            oss << "- [" << s.step_index << "] " << s.action_kind;
            if (!s.tool_name.empty()) oss << " " << s.tool_name << "(" << s.tool_args << ")";
            oss << " -> " << (s.succeeded ? "OK: " : "ERR: ") << s.observation_summary << "\n";
        }
    }
    oss << "\nTentukan TEPAT SATU aksi berikutnya dalam Format-A.";
    return oss.str();
}

std::string build_progress_summary_for_reply(const CognitiveStore& store, int64_t goal_id) {
    if (goal_id <= 0) return "";
    auto g = store.get_goal(goal_id);
    if (!g) return "";

    if (g->work_visibility == WorkVisibility::TurnTask && g->status == GoalStatus::Achieved &&
        !g->result_summary.empty()) {
        return "[HASIL PENALARAN / EKSEKUSI]\n" + g->result_summary;
    }

    std::ostringstream oss;
    oss << "Goal #" << g->goal_id << " (" << g->title << ") status=" << goal_status_name(g->status)
        << " difficulty=" << difficulty_class_name(g->difficulty)
        << " branches=" << g->branch_count
        << " steps=" << g->step_count << "/" << g->max_steps;
    if (!g->result_summary.empty()) oss << "\nHasil: " << g->result_summary;

    const auto steps = store.list_steps(goal_id, 3);
    if (!steps.empty()) {
        oss << "\nLangkah terbaru:";
        for (const auto& s : steps) {
            oss << "\n- " << s.action_kind << ": " << s.observation_summary;
        }
    }
    return oss.str();
}

std::string append_context_extras(CognitiveStore& store, const GoalTask& goal,
                                 const AgentProfile& profile, int64_t now_ms) {
    std::string extra;
    auto root = std::optional<GoalTask>(goal);
    std::unordered_set<int64_t> branch{goal.goal_id};
    while (root && root->parent_goal_id > 0 && branch.insert(root->parent_goal_id).second)
        root = store.get_goal(root->parent_goal_id);
    if (root && root->metadata.contains("work_revisions")) {
        for (const auto& revision : root->metadata.at("work_revisions")) {
            const auto scope = revision.at("goal_id").get<int64_t>();
            if (branch.count(scope)) extra += "\nRevisi pengguna untuk #" + std::to_string(scope) + ": " +
                                             revision.at("instruction").get<std::string>();
        }
    }
    if (auto handoff = store.get_handoff_for_goal(goal.goal_id)) {
        handoff->status = "in_progress";
        handoff->to_agent = profile.agent_id;
        handoff->updated_at_ms = now_ms;
        (void)store.update_handoff(*handoff);
        extra += "\nObjective: " + handoff->objective + "\nSuccess: " + handoff->success_criteria;
        for (const auto& artifact : handoff->input_artifacts) extra += "\nInput: " + artifact;
    }
    for (const auto dependency : goal.depends_on) {
        if (auto handoff = store.get_handoff_for_goal(dependency))
            for (const auto& artifact : handoff->output_artifacts) extra += "\nInput: " + artifact;
    }
    return extra;
}

bool should_emit_goal_update_outbox(const GoalTask& goal) {
    return goal.work_visibility == WorkVisibility::UserWork &&
           goal.return_target != ReturnTarget::Tier2 && goal.parent_goal_id == 0;
}

void suspend_goal_for_user(CognitiveStore& store, GoalTask& goal,
                           AgendaIntention& intention, const std::string& question,
                           int64_t now_ms) {
    goal.status = GoalStatus::Blocked;
    goal.updated_at_ms = now_ms;
    intention.status = IntentionStatus::Fulfilled;
    intention.updated_at_ms = now_ms;
    (void)store.update_goal(goal);
    (void)store.update_intention(intention);
    (void)store.append_step({0, goal.goal_id, ++goal.step_count, "ASK_USER", "", "", question, true, now_ms});
    // ASK_USER resolves the current run. Leaving its deferred reply active would
    // make the agenda emit the same question again on every worker-loop pass.
    for (auto reply : store.list_intentions(true)) {
        if (reply.kind != IntentionKind::ReplyUser || reply.linked_goal_id != goal.goal_id) continue;
        reply.status = IntentionStatus::Fulfilled;
        reply.updated_at_ms = now_ms;
        (void)store.update_intention(reply);
    }
    auto parent = store.get_goal(goal.parent_goal_id);
    while (parent) {
        if (parent->metadata.value("curiosity", false)) {
            parent->status = GoalStatus::Blocked;
            parent->updated_at_ms = now_ms;
            (void)store.update_goal(*parent);
            for (auto pending : store.list_intentions(true)) {
                if (pending.linked_goal_id != parent->goal_id) continue;
                if (pending.kind != IntentionKind::Curiosity && pending.kind != IntentionKind::ReplyUser) continue;
                pending.status = IntentionStatus::Fulfilled;
                pending.updated_at_ms = now_ms;
                (void)store.update_intention(pending);
            }
            break;
        }
        parent = store.get_goal(parent->parent_goal_id);
    }
}

} // namespace

CognitiveCore::~CognitiveCore() {
    close();
}

void CognitiveCore::emit_log(const std::string& summary, const std::string& detail) const {
    if (log_sink_) log_sink_("COGNITIVE", summary, detail);
}

CognitiveTraits CognitiveCore::get_traits() const {
    return traits_fn_ ? traits_fn_() : CognitiveTraits{};
}

AffectContext CognitiveCore::get_affect(const std::string& session_id) const {
    return affect_fn_ ? affect_fn_(session_id) : AffectContext{};
}

static std::string format_worker_prompt(const std::string& available) {
    std::ostringstream oss;
    oss << "Kamu adalah worker kognitif otonom yang menyelesaikan Goal langkah demi langkah.\n"
        << "ATURAN BUKTI WAJIB: Untuk jawaban dan kesimpulan informasional, gunakan hanya record relevan di [MEMORI RELEVAN], hasil tool memory_recall, atau hasil tool yang secara eksplisit diperoleh pada goal curiosity. Pengetahuan bawaan model, dugaan, dan riwayat percakapan bukan bukti. Jika belum ada record relevan, gunakan memory_recall bila tersedia. Jika hasilnya kosong/tidak relevan dan jawaban pengguna dapat menutup gap pengetahuan yang penting, pilih ACTION: ASK_USER dengan satu pertanyaan spesifik; ini akan menahan Goal sampai pengguna menjawab. Jika tidak ada pertanyaan berguna, pilih ACTION: COMPLETE dan nyatakan bahwa informasi belum diketahui karena sumber berbukti tidak ditemukan.\n"
        << "Pilih TEPAT SATU aksi dalam Format-A berikut:\n"
        << "1) ACTION: TOOL\n   TOOL: <nama_tool>\n   ARGS: <argumen>\n"
        << "2) ACTION: DECOMPOSE\n   SUBGOALS:\n   - <sub-tugas 1>\n   - <sub-tugas 2>\n"
        << "3) ACTION: SLEEP\n   SECONDS: <detik>\n   REASON: <alasan>\n"
        << "4) ACTION: ASK_USER\n   TEXT: <pertanyaan jelas>\n"
        << "5) ACTION: COMPLETE\n   TEXT: <ringkasan hasil akhir>\n"
        << "6) ACTION: FAIL\n   TEXT: <alasan kegagalan jujur>\n\n"
        << "TOOLS TERSEDIA:\n" << available;
    return oss.str();
}

std::string CognitiveCore::worker_system_prompt(const ToolRegistry& tools) {
    return format_worker_prompt(tools.render_tools_prompt());
}

std::string CognitiveCore::reasoning_system_prompt(const std::vector<std::string>& capabilities) {
    std::ostringstream prompt;
    prompt << "Kamu adalah ruang berpikir dalam dan perencana (Tier 2). Analisis bukti secara objektif tanpa gaya percakapan.\n"
           << "ATURAN BUKTI WAJIB: Gunakan record relevan di [MEMORI RELEVAN], hasil memory_recall, dan untuk goal curiosity hanya hasil tool/delegasi yang tercatat pada goal tersebut. Jangan memakai pengetahuan pretrained, dugaan, atau isi percakapan sebagai bukti. Jika konteks belum memuat record relevan dan [PLANNER CURIOSITY SIAP] tidak ada, tugaskan memory_recall dengan ACTION: INTENT bila kapabilitas itu tersedia. Jika planner curiosity hadir, pilih metodenya sesuai aturan planner. Jika semua metode gagal dan pengguna dapat memberi konteks penting, pilih ACTION: ASK_USER; jika tidak, nyatakan belum diketahui karena sumber berbukti tidak ditemukan.\n"
        << "Jika pesan goal memuat [PLANNER CURIOSITY SIAP], jangan membuat planner baru: pilih salah satu metode siap pakai yang sesuai dan teruskan dengan ACTION: INTENT ke Tier 3; jika metode yang tepat memerlukan konteks pribadi pengguna, gunakan ACTION: ASK_USER. Jangan mengulang eskalasi yang sudah dikerjakan dan jangan menyimpulkan fakta tanpa bukti.\n"
           << "Pilih satu aksi Format-A. ACTION: INTENT dengan INTENT untuk menugaskan satu pekerjaan Tier 3. "
           << "PLAN dengan TITLE, SUCCESS, CAPABILITY, IMPORTANCE dan SUBGOALS untuk rencana DAG. "
           << "ACTION: COMPLETE dengan TEXT untuk kesimpulan netral. ACTION: ASK_USER, ACTION: SLEEP, atau ACTION: FAIL juga tersedia.\n"
           << "Kapabilitas tersedia:";
    for (const auto& capability : capabilities) prompt << ' ' << capability;
    return prompt.str();
}

std::string CognitiveCore::single_task_system_prompt(const std::string& tools,
                                                       const std::string& role_instruction) {
    std::ostringstream prompt;
    prompt << "Kamu adalah eksekutor 1 tugas terfokus (Tier 3). Jangan membuat rencana jangka panjang.\n"
           << "ATURAN BUKTI WAJIB: Untuk jawaban informasional, gunakan hanya record relevan di [MEMORI RELEVAN] atau hasil memory_recall. Jangan mengisi kekosongan dari pengetahuan bawaan atau tebakan. Jika record belum diberikan, gunakan memory_recall bila tersedia; jika hasilnya kosong/tidak relevan dan pengguna mungkin tahu jawabannya, pilih ACTION: ASK_USER dengan satu pertanyaan spesifik. Jika tidak, pilih ACTION: COMPLETE dan nyatakan bahwa informasi belum diketahui karena tidak ada memori relevan.\n"
           << "Pilih satu aksi Format-A: ACTION: TOOL dengan TOOL dan ARGS, ACTION: COMPLETE dengan TEXT, "
           << "ACTION: ASK_USER dengan TEXT, atau ACTION: FAIL dengan TEXT.\nTOOLS TERSEDIA:\n" << tools;
    if (!role_instruction.empty()) prompt << '\n' << role_instruction;
    return prompt.str();
}

bool CognitiveCore::open(const CognitiveCoreConfig& cfg,
                         std::string& error_out,
                         ExperienceMemoryProvider::Ptr memory_provider,
                         CognitiveLogSink log_sink) {
    close();
    cfg_      = cfg;
    log_sink_ = std::move(log_sink);

    if (cfg_.db_path.empty()) {
        error_out = "CognitiveCoreConfig::db_path kosong";
        return false;
    }
    memory_backend_ = std::make_shared<RuntimeMemoryBackend>(*this, "");
    if (!memory_activation_backend_) memory_activation_backend_ = memory_backend_;
    grounding_validator_.configure(cfg_.memory_activation.grounding);
    memory_activation_ = std::make_unique<::simulacrum::cognitive::MemoryActivationEngine>(
        cfg_.memory_activation, memory_activation_backend_);
    if (!store_.open(cfg_.db_path, error_out, log_sink_)) return false;

    if (cfg_.register_builtin_tools) {
        tools_.register_builtin_workspace_tools();
    }

    estimator_.configure(&store_, std::move(memory_provider), log_sink_);
    policy_.set_log_sink(log_sink_);

    open_ = true;
    // Reconcile old ASK_USER runs that left their agenda intention active.
    // A blocked goal is waiting for input and must not be re-selected at startup.
    for (auto intention : store_.list_intentions(true)) {
        if (intention.kind != IntentionKind::AdvanceGoal && intention.kind != IntentionKind::Curiosity) continue;
        const auto goal = store_.get_goal(intention.linked_goal_id);
        if (!goal || goal->status != GoalStatus::Blocked) continue;
        intention.status = IntentionStatus::Fulfilled;
        intention.updated_at_ms = now_epoch_ms();
        (void)store_.update_intention(intention);
    }
    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now_epoch_ms(), "idle");
    }
    emit_log("CognitiveCore opened: " + cfg_.db_path);
    return true;
}

void CognitiveCore::close() {
    stop();
    if (open_) {
        store_.close();
        open_ = false;
    }
}

void CognitiveCore::set_worker_decide_fn(WorkerDecideFn fn)   { worker_decide_fn_  = std::move(fn); }
void CognitiveCore::set_reasoning_decide_fn(ReasoningDecideFn fn) { reasoning_decide_fn_ = std::move(fn); }
void CognitiveCore::set_intent_resolve_fn(IntentResolveFn fn) { intent_resolve_fn_ = std::move(fn); }
void CognitiveCore::set_memory_context_fn(MemoryContextFn fn) { memory_context_fn_ = std::move(fn); }
void CognitiveCore::set_memory_activation_backend(::simulacrum::cognitive::IMemoryActivationBackend::Ptr backend) {
    memory_activation_backend_ = backend ? std::move(backend) : memory_backend_;
    if (memory_activation_) memory_activation_->set_backend(memory_activation_backend_);
}
void CognitiveCore::notify_memory_event(const std::string& id, const std::string& kind,
                                        const std::string& topic_id) {
    if (memory_activation_) {
        if (kind == "all" || kind == "reset" || kind == "MemorySuperseded" ||
            kind == "InstructionChanged" || id.empty()) memory_activation_->mark_all_stale();
        else memory_activation_->mark_memory_changed(id);
    }

    if (kind == "KnowledgeGapResolved" || kind == "MemoryAdded") {
        const int64_t now = now_epoch_ms();
        for (auto goal : store_.list_goals(false)) {
            if (goal.status != GoalStatus::Blocked ||
                goal.metadata.value("blocked_reason", std::string{}) != "knowledge_gap") continue;
            if (!topic_id.empty() && !goal.topic_id.empty() && goal.topic_id != topic_id) continue;

            goal.status = GoalStatus::InProgress;
            goal.metadata.erase("blocked_reason");
            goal.updated_at_ms = now;
            if (!store_.update_goal(goal)) continue;

            bool has_intention = false;
            for (auto intention : store_.list_intentions(true)) {
                if (intention.linked_goal_id != goal.goal_id || intention.kind != IntentionKind::AdvanceGoal) continue;
                intention.status = IntentionStatus::Active;
                intention.defer_until_ms = now;
                intention.updated_at_ms = now;
                (void)store_.update_intention(intention);
                has_intention = true;
            }
            if (!has_intention) {
                AgendaIntention wake;
                wake.session_id = cfg_.default_session_id;
                wake.kind = IntentionKind::AdvanceGoal;
                wake.linked_goal_id = goal.goal_id;
                wake.cue_text = goal.title;
                wake.urgency = std::clamp(goal.importance, 0.0f, 1.0f);
                wake.ease_snapshot = goal.ease;
                wake.created_at_ms = wake.updated_at_ms = now;
                (void)store_.create_intention(wake);
            }
        }
    }
    notify_wake();
}
void CognitiveCore::set_persist_execution_episode_fn(PersistExecutionEpisodeFn fn) {
    persist_execution_episode_fn_ = std::move(fn);
}
void CognitiveCore::set_persist_reflected_lesson_fn(PersistReflectedLessonFn fn) {
    persist_reflected_lesson_fn_ = std::move(fn);
}
int64_t CognitiveCore::schedule_reflection(int64_t goal_id, const std::string& episode_id,
                                           const std::string& session_id) {
    if (!open_ || goal_id <= 0 || episode_id.empty()) return 0;
    for (const auto& existing : store_.list_intentions(false)) {
        if (existing.kind == IntentionKind::MaintainMemory &&
            existing.payload.value("maintenance_kind", std::string{}) == "reflect_experience" &&
            existing.payload.value("episode_id", std::string{}) == episode_id) return existing.intention_id;
    }
    const int64_t now = now_epoch_ms();
    nlohmann::json prior_json = nlohmann::json::array();
    if (const auto goal = store_.get_goal(goal_id)) {
        for (const auto& experience : store_.find_similar_experiences(goal->title, goal->topic_id, 5)) {
            prior_json.push_back({
                {"exp_id", experience.exp_id}, {"goal_title", experience.goal_title},
                {"topic_id", experience.topic_id}, {"steps_taken", experience.steps_taken},
                {"branch_count", experience.branch_count}, {"succeeded", experience.succeeded},
                {"duration_ms", experience.duration_ms}, {"summary", experience.summary},
                {"created_at_ms", experience.created_at_ms}
            });
        }
    }
    AgendaIntention intention;
    intention.session_id = session_id.empty() ? cfg_.default_session_id : session_id;
    intention.kind = IntentionKind::MaintainMemory;
    intention.linked_goal_id = goal_id;
    intention.cue_text = "reflect execution episode " + episode_id;
    intention.urgency = 0.25f;
    intention.ease_snapshot = 0.8f;
    intention.payload = {{"maintenance_kind", "reflect_experience"}, {"episode_id", episode_id},
                         {"prior_experiences", std::move(prior_json)}};
    intention.status = IntentionStatus::Active;
    intention.created_at_ms = intention.updated_at_ms = now;
    const int64_t id = store_.create_intention(intention);
    if (id > 0) notify_wake();
    return id;
}
void CognitiveCore::set_memory_persist_fn(MemoryPersistFn fn) { memory_persist_fn_ = std::move(fn); }
void CognitiveCore::set_deferred_reply_fn(DeferredReplyFn fn) { deferred_reply_fn_ = std::move(fn); }
void CognitiveCore::set_maintenance_fn(MaintenanceFn fn)      { maintenance_fn_    = std::move(fn); }
void CognitiveCore::set_traits_provider(TraitsFn fn)          { traits_fn_         = std::move(fn); }
void CognitiveCore::set_affect_provider(AffectFn fn)          { affect_fn_         = std::move(fn); }
void CognitiveCore::set_outbox_notify_fn(OutboxNotifyFn fn)   { outbox_notify_fn_  = std::move(fn); }

void CognitiveCore::start() {
    if (!open_ || running_.load(std::memory_order_acquire)) return;
    stop_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    worker_thread_ = std::thread([this]() { worker_loop(); });
}

void CognitiveCore::stop() {
    stop_requested_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> alk(abort_mtx_);
        if (active_abort_) active_abort_->store(true, std::memory_order_relaxed);
    }
    notify_wake();
    if (worker_thread_.joinable()) worker_thread_.join();
    running_.store(false, std::memory_order_release);
}

void CognitiveCore::notify_wake() {
    {
        std::lock_guard<std::mutex> lock(wake_mtx_);
        ++wake_generation_;
    }
    wake_cv_.notify_all();
}

void CognitiveCore::preempt_for_foreground() {
    foreground_active_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> alk(abort_mtx_);
        if (active_abort_) active_abort_->store(true, std::memory_order_release);
    }
    // step_once holds this lock through both tool execution and its durable checkpoint.
    std::lock_guard<std::mutex> boundary(exec_mtx_);
}

void CognitiveCore::release_foreground() {
    foreground_active_.store(false, std::memory_order_release);
    notify_wake();
}

void CognitiveCore::emit_outbox(const ProactiveOutboxItem& item) {
    ProactiveOutboxItem saved = item;
    saved.outbox_id = store_.push_outbox(saved);
    if (outbox_notify_fn_) outbox_notify_fn_(saved);
}

void CognitiveCore::wake_deferred_replies_for_goal(int64_t goal_id, int64_t now_ms) {
    if (goal_id <= 0) return;
    const auto ints = store_.list_intentions(true);
    for (auto it : ints) {
        if (it.kind == IntentionKind::ReplyUser && it.status == IntentionStatus::Deferred && it.linked_goal_id == goal_id) {
            it.defer_until_ms = now_ms; it.urgency = std::min(1.0f, it.urgency + 0.35f); it.updated_at_ms = now_ms;
            (void)store_.update_intention(it);
        }
    }
}

std::vector<::simulacrum::cognitive::MemoryCandidate> CognitiveCore::retrieve_memories(
    const ::simulacrum::cognitive::RecallInstruction& instruction,
    const ::simulacrum::cognitive::RetrievalPolicy& policy) {
    std::vector<::simulacrum::cognitive::MemoryCandidate> result;
    if (!memory_context_fn_) return result;
    int64_t goal_id = 0;
    try {
        goal_id = std::stoll(instruction.intention);
    } catch (const std::exception&) {
        return result;
    }
    if (auto goal = store_.get_goal(goal_id)) {
        const auto context = memory_context_fn_(*goal, instruction.query);
        if (!context.empty()) {
            ::simulacrum::cognitive::MemoryCandidate candidate;
            candidate.id = "memory_context_fn";
            candidate.content = context;
            candidate.relevance = 1.0;
            result.push_back(std::move(candidate));
        }
    }
    (void)policy;
    return result;
}

CognitiveCore::StepMemoryContext CognitiveCore::prepare_step_memory(
        const AgendaIntention& intention, const GoalTask& goal,
        ::simulacrum::cognitive::RecallOperationKind operation,
        const std::string& tier, const std::string& query,
        const std::string& action_hint, int64_t now_ms) {
    StepMemoryContext context;
    if (memory_activation_) {
        ::simulacrum::cognitive::MemoryActivationRequest request;
        request.intention_id = intention.intention_id;
        request.intention = std::to_string(goal.goal_id);
        request.query = query;
        request.operation = operation;
        request.tier = tier;
        request.topic_id = goal.topic_id;
        request.action_hint = action_hint;
        request.now_ms = now_ms;
        request.limit = cfg_.memory_activation.max_results;
        context.frame = memory_activation_->ensure_fresh_frame(request);
        context.grounding = grounding_validator_.evaluate(context.frame, action_hint);
        context.text = context.frame.render();
    }
    if (context.text.empty() && memory_context_fn_) context.text = memory_context_fn_(goal, query);
    return context;
}

bool CognitiveCore::is_tool_blocked_by_mandatory(
        const ::simulacrum::cognitive::GroundingAssessment& grounding) const {
    return grounding.blocked_by_instruction || grounding.status == ::simulacrum::cognitive::GroundingStatus::MandatoryBlocked;
}

CognitiveCore::AtomicExecOutcome CognitiveCore::execute_atomic_intent_locked(
        const AgendaIntention& it, GoalTask& goal, const AgentProfile& profile,
        const std::string& tool_name, const std::string& tool_args,
        const std::string& expected_outcome, int64_t now_ms, bool approval_granted) {
    AtomicExecOutcome outcome;
    auto& ai = outcome.intent;
    ai.goal_id = goal.goal_id;
    ai.intention_id = it.intention_id;
    ai.action = tool_name;
    ai.arguments_raw = tool_args;
    ai.expected_outcome = expected_outcome;
    ai.preconditions = {"mandatory_compliant", "tool_allowed", "workspace_available"};
    ai.created_at_ms = ai.updated_at_ms = now_ms;
    try {
        const auto parsed = nlohmann::json::parse(tool_args);
        if (parsed.is_object()) ai.arguments_json = parsed;
    } catch (...) {
        ai.arguments_json = nlohmann::json::object();
    }

    ::simulacrum::cognitive::MemoryActivationFrame frame;
    ::simulacrum::cognitive::GroundingAssessment grounding;
    if (memory_activation_) {
        ::simulacrum::cognitive::MemoryActivationRequest request;
        request.intention_id = it.intention_id;
        request.intention = std::to_string(goal.goal_id);
        request.query = tool_name + " " + tool_args + " " + expected_outcome;
        request.operation = ::simulacrum::cognitive::RecallOperationKind::Execute;
        request.tier = "tool";
        request.topic_id = goal.topic_id;
        request.action_hint = tool_name;
        request.now_ms = now_ms;
        request.limit = cfg_.memory_activation.max_results;
        frame = memory_activation_->ensure_fresh_frame(request);
        grounding = grounding_validator_.evaluate(frame, tool_name);
        std::unordered_set<std::string> refs;
        for (const auto& item : frame.memories)
            if (!item.memory.id.empty() && refs.insert(item.memory.id).second) ai.memory_refs.push_back(item.memory.id);
        for (const auto& item : frame.primed_memories)
            if (!item.memory.id.empty() && refs.insert(item.memory.id).second) ai.memory_refs.push_back(item.memory.id);
    }

    const int64_t atomic_id = store_.create_atomic_intent(ai);
    if (atomic_id <= 0) {
        outcome.blocked = true;
        outcome.observation.goal_id = goal.goal_id;
        outcome.observation.action = tool_name;
        outcome.observation.error_kind = "precondition_failed";
        outcome.observation.outcome_summary = "Gagal membuat checkpoint AtomicIntent.";
        outcome.observation.created_at_ms = now_ms;
        return outcome;
    }
    ai.atomic_intent_id = atomic_id;
    auto persist_block = [&](const std::string& error_kind, const std::string& reason, bool approval) {
        ai.status = AtomicIntentStatus::Blocked;
        ai.block_reason = reason;
        ai.updated_at_ms = now_epoch_ms();
        outcome.blocked = !approval;
        outcome.needs_approval = approval;
        outcome.observation.atomic_intent_id = ai.atomic_intent_id;
        outcome.observation.goal_id = goal.goal_id;
        outcome.observation.action = tool_name;
        outcome.observation.succeeded = false;
        outcome.observation.outcome_summary = reason;
        outcome.observation.error_kind = error_kind;
        outcome.observation.memory_refs = ai.memory_refs;
        outcome.observation.created_at_ms = ai.updated_at_ms;
        (void)store_.transaction([&] {
            return store_.update_atomic_intent(ai) && store_.record_observation(outcome.observation) > 0;
        });
    };

    if (is_tool_blocked_by_mandatory(grounding)) {
        const std::string reason = grounding.blocking_reasons.empty()
            ? "Diblokir oleh instruksi wajib." : grounding.blocking_reasons.front();
        persist_block("mandatory_blocked", reason, false);
        return outcome;
    }
    if (!tools_.find(tool_name) || !agents_.is_tool_allowed(profile, tool_name)) {
        persist_block("precondition_failed", "tool_allowed gagal: " + tool_name, false);
        return outcome;
    }
    const std::string root = !goal.workspace_root.empty() ? goal.workspace_root : cfg_.default_workspace_root;
    if (tool_name.rfind("fs_", 0) == 0 && root.empty()) {
        persist_block("precondition_failed", "workspace_available gagal: root kosong", false);
        return outcome;
    }
    if (!approval_granted && tools_.requires_approval(tool_name, cfg_.tool_policy)) {
        persist_block("approval_required", "Menunggu persetujuan untuk " + tool_name, true);
        return outcome;
    }

    ai.status = AtomicIntentStatus::Validated;
    ai.updated_at_ms = now_epoch_ms();
    if (!store_.update_atomic_intent(ai)) {
        persist_block("precondition_failed", "Gagal menyimpan validasi AtomicIntent.", false);
        return outcome;
    }
    if (!reserve_tool_write(goal, tool_name)) {
        persist_block("precondition_failed", "Gagal menyimpan checkpoint awal tool.", false);
        return outcome;
    }
    ai.status = AtomicIntentStatus::Executing;
    ai.updated_at_ms = now_epoch_ms();
    if (!store_.update_atomic_intent(ai)) {
        persist_block("precondition_failed", "Gagal menyimpan status executing.", false);
        return outcome;
    }

    const auto started = std::chrono::steady_clock::now();
    const auto result = tools_.execute(tool_name, tool_args, root, cfg_.tool_policy);
    const auto ended = std::chrono::steady_clock::now();
    outcome.executed = true;
    outcome.succeeded = result.ok;
    ai.status = result.ok ? AtomicIntentStatus::Succeeded : AtomicIntentStatus::Failed;
    ai.block_reason = result.ok ? "" : result.error;
    ai.updated_at_ms = now_epoch_ms();
    outcome.observation.atomic_intent_id = ai.atomic_intent_id;
    outcome.observation.goal_id = goal.goal_id;
    outcome.observation.action = tool_name;
    outcome.observation.succeeded = result.ok;
    outcome.observation.outcome_summary = result.ok ? result.output : result.error;
    outcome.observation.error_kind = result.ok ? "" : "tool_error";
    outcome.observation.memory_refs = ai.memory_refs;
    outcome.observation.duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(ended - started).count();
    outcome.observation.created_at_ms = ai.updated_at_ms;
    (void)store_.transaction([&] {
        return store_.update_atomic_intent(ai) && store_.record_observation(outcome.observation) > 0;
    });
    if (!result.ok && !ai.memory_refs.empty())
        notify_memory_event(ai.memory_refs.front(), "ProcedureFailed", goal.topic_id);
    return outcome;
}

void CognitiveCore::refresh_snapshot_locked(int64_t now_ms,
                                            const std::string& activity_override,
                                            const GoalTask* active_goal,
                                            const std::string& last_reason,
                                            bool chose_silence) {
    if (!open_) return;

    const auto goals = store_.list_goals(true);
    const auto ints  = store_.list_intentions(true);

    CognitiveSnapshot s;
    s.open_goals_count        = goals.size();
    s.active_intentions_count = ints.size();
    s.unread_outbox_count     = store_.undelivered_outbox_count();

    for (const auto& g : goals) {
        if (g.difficulty == DifficultyClass::Hard) ++s.hard_goals_count;
        if (g.status == GoalStatus::WaitingApproval) ++s.pending_approvals_count;
    }

    int64_t min_reply_rem = -1;
    for (const auto& it : ints) {
        if (it.kind == IntentionKind::ReplyUser && it.has_defer_deadline()) {
            const int64_t rem = std::max<int64_t>(0, it.defer_deadline_ms() - now_ms);
            if (min_reply_rem < 0 || rem < min_reply_rem) min_reply_rem = rem;
        }
    }
    if (min_reply_rem >= 0) {
        s.reply_deferred           = true;
        s.reply_defer_remaining_ms = min_reply_rem;
    }

    if (active_goal) {
        s.active_goal_id        = active_goal->goal_id;
        s.active_goal_title     = active_goal->title;
        s.active_goal_diff      = active_goal->difficulty;
        s.active_goal_step      = active_goal->step_count;
        s.active_goal_max_steps = active_goal->max_steps;
        s.active_goal_branches  = active_goal->branch_count;
    }

    s.last_chose_silence   = chose_silence;
    s.last_decision_reason = last_reason.empty() ? snapshot_.last_decision_reason : last_reason;

    if (!activity_override.empty()) {
        s.current_activity = activity_override;
    } else if (active_goal) {
        s.current_activity = "mengerjakan Goal#" + std::to_string(active_goal->goal_id);
    } else if (s.pending_approvals_count > 0) {
        s.current_activity = "menunggu izin";
    } else if (s.reply_deferred) {
        s.current_activity = "menunda balasan";
    } else if (chose_silence) {
        s.current_activity = "diam";
    } else {
        s.current_activity = "idle";
    }

    snapshot_ = std::move(s);
}

CognitiveSnapshot CognitiveCore::snapshot(int64_t now_ms) const {
    const int64_t now = now_ms > 0 ? now_ms : now_epoch_ms();
    std::lock_guard<std::mutex> slk(snap_mtx_);
    CognitiveSnapshot copy = snapshot_;
    if (open_) {
        const auto ints = store_.list_intentions(true);
        copy.active_intentions_count = ints.size();
        int64_t min_rem = -1;
        for (const auto& it : ints) {
            if (it.kind == IntentionKind::ReplyUser && it.has_defer_deadline()) {
                const int64_t rem = std::max<int64_t>(0, it.defer_deadline_ms() - now);
                if (min_rem < 0 || rem < min_rem) min_rem = rem;
            }
        }
        copy.reply_deferred           = (min_rem >= 0);
        copy.reply_defer_remaining_ms = (min_rem >= 0) ? min_rem : 0;
        copy.unread_outbox_count      = store_.undelivered_outbox_count();
    }
    return copy;
}

std::string CognitiveCore::format_status_line(const CognitiveSnapshot& s) {
    std::ostringstream oss;
    if (s.active_goal_id > 0) {
        oss << "[KERJA: #" << s.active_goal_id << " " << s.active_goal_title
            << " (" << s.active_goal_step << "/" << s.active_goal_max_steps
            << " · " << difficulty_class_name(s.active_goal_diff);
        if (s.active_goal_branches > 0) oss << "/" << s.active_goal_branches << "cabang";
        oss << ")]";
    } else if (s.pending_approvals_count > 0) {
        oss << "[BUTUH IZIN: " << s.pending_approvals_count << " (/approve)]";
    } else if (s.last_chose_silence) {
        oss << "[DIAM: " << (s.last_decision_reason.empty() ? "tidak direspons" : s.last_decision_reason) << "]";
    } else if (s.reply_deferred) {
        oss << "[MENUNDA BALAS]";
    } else {
        oss << "[IDLE]";
    }

    if (s.reply_deferred) {
        const int64_t sec = (s.reply_defer_remaining_ms + 999) / 1000;
        oss << " | balas dlm " << sec << "s";
    }
    oss << " | goal: " << s.open_goals_count;
    if (s.hard_goals_count > 0) oss << "(" << s.hard_goals_count << " sulit)";
    oss << " | agenda: " << s.active_intentions_count;
    return oss.str();
}

bool CognitiveCore::apply_work_command_locked(const IncomingMessageInput& in, int64_t root_id,
                                              int64_t now, std::string& message) {
    auto root = store_.get_goal(root_id);
    auto target = store_.get_goal(in.referenced_goal_id);
    if (!root || !target) return false;
    if (root->is_terminal() || (in.work_command == WorkCommand::Revise && target->is_terminal())) {
        message = "Tujuan ini sudah selesai. Pilih pekerjaan aktif untuk perubahan tersebut.";
        return true;
    }
    if (in.work_command == WorkCommand::Revise) {
        root->metadata["work_revisions"].push_back({
            {"goal_id", target->goal_id}, {"instruction", in.work_instruction.empty() ? in.user_text : in.work_instruction}
        });
        root->updated_at_ms = now;
        if (!store_.update_goal(*root)) return false;
        if (target->goal_id == root->goal_id) target = root;
        // Pending proposals for the affected branch were generated from old instructions.
        std::vector<GoalTask> pending{*target};
        std::unordered_set<int64_t> visited;
        while (!pending.empty()) {
            auto g = std::move(pending.back());
            pending.pop_back();
            if (!visited.insert(g.goal_id).second) return false;
            if (g.status == GoalStatus::WaitingApproval) {
                g.status = GoalStatus::InProgress;
                g.metadata.erase("pending_approval");
                g.updated_at_ms = now;
                if (!store_.update_goal(g)) return false;
            }
            for (auto& child : store_.list_goals(false, g.goal_id)) pending.push_back(std::move(child));
        }
        message = "Revisi tersimpan untuk #" + std::to_string(target->goal_id) + " (" + target->title + ").";
    } else {
        const bool pause = in.work_command == WorkCommand::Pause;
        root->metadata["work_paused"] = pause;
        root->updated_at_ms = now;
        if (!store_.update_goal(*root)) return false;
        message = "Pekerjaan #" + std::to_string(root->goal_id) + " (" + root->title +
                  (pause ? ") ditunda." : ") dilanjutkan.");
    }
    return true;
}

IncomingMessageResult CognitiveCore::submit_user_message(const IncomingMessageInput& in) {
    IncomingMessageResult res;
    if (!open_) return res;

    const int64_t now    = in.now_ms > 0 ? in.now_ms : now_epoch_ms();
    const std::string sid = in.session_id.empty() ? "default" : in.session_id;
    const auto traits    = get_traits();

    // 1. Jika pesan melahirkan GoalTask baru, estimasi kesulitannya dari pengalaman & buat niat kerja
    if (in.spawns_goal) {
        const std::string title = !in.goal_title.empty() ? in.goal_title : in.user_text;
        const auto est = estimator_.estimate_initial(title, in.goal_description, in.topic_id);

        GoalTask g;
        g.title            = title;
        g.description      = !in.goal_description.empty() ? in.goal_description : in.user_text;
        g.success_criteria = in.goal_success_criteria;
        g.topic_id         = in.topic_id;
        g.workspace_root   = !in.workspace_root.empty() ? in.workspace_root : cfg_.default_workspace_root;
        g.source           = GoalSource::UserRequest;
        g.status           = GoalStatus::Open;
        g.importance       = std::clamp(in.goal_importance, 0.0f, 1.0f);
        g.ease             = est.ease;
        g.difficulty       = est.difficulty;
        g.max_steps        = in.goal_max_steps > 0 ? in.goal_max_steps : cfg_.default_max_steps;
        g.role             = in.goal_role;
        g.return_target    = in.return_target;
        g.work_visibility  = in.work_visibility;
        if (!in.intent_text.empty()) g.metadata["intent_text"] = in.intent_text;
        g.created_at_ms    = now;
        g.updated_at_ms    = now;
        res.created_goal_id = in.plan ? GoalPlanner::materialize_plan(*in.plan, store_, estimator_, g, sid, &res.work_intention_id)
                                      : store_.create_goal(g);

        if (res.created_goal_id > 0 && !in.plan) {
            AgendaIntention work;
            work.session_id     = sid;
            work.kind           = IntentionKind::AdvanceGoal;
            work.linked_goal_id = res.created_goal_id;
            work.cue_text       = title;
            work.urgency        = std::max(0.55f, in.urgency);
            work.ease_snapshot  = est.ease;
            work.status         = IntentionStatus::Active;
            work.created_at_ms  = now;
            work.updated_at_ms  = now;
            res.work_intention_id = store_.create_intention(work);
        }
    }

    // 2. Bangun kandidat AgendaIntention ReplyUser
    AgendaIntention reply;
    reply.session_id         = sid;
    reply.kind               = IntentionKind::ReplyUser;
    reply.linked_goal_id     = in.spawns_goal ? res.created_goal_id : in.referenced_goal_id;
    reply.cue_text           = in.user_text;
    if (in.work_command != WorkCommand::None && !in.referenced_goal_id) {
        reply.payload["pending_work_command"] = in.work_command;
        reply.payload["work_instruction"] = in.work_instruction.empty() ? in.user_text : in.work_instruction;
    }
    reply.urgency            = std::clamp(in.urgency, 0.0f, 1.0f);
    reply.social_expectation = std::clamp(in.social_expectation, 0.0f, 1.0f);
    reply.ease_snapshot      = 0.70f;
    reply.max_defer_ms       = in.max_defer_ms > 0 ? in.max_defer_ms : traits.default_reply_max_defer_ms;
    reply.created_at_ms      = now;
    reply.updated_at_ms      = now;

    // 3. Evaluasi lewat PersonalityDecisionPolicy terhadap seluruh niat & goal aktif
    if (in.foreground_reply && !in.spawns_goal) {
        res.decision.kind = ReplyDecisionKind::ReplyNow;
        res.decision.reason = "foreground conversation";
    } else {
        const auto active_ints  = store_.list_intentions(true, sid);
        const auto active_goals = store_.list_goals(false);
        std::unordered_map<int64_t, GoalTask> goals_by_id;
        for (const auto& g : active_goals) goals_by_id[g.goal_id] = g;

        res.decision = policy_.evaluate_incoming_reply(reply, active_ints, goals_by_id, traits, get_affect(sid), now);
    }
    reply.decision_reason = res.decision.reason;

    if (res.decision.kind == ReplyDecisionKind::ReplyNow) {
        reply.status = IntentionStatus::Executing;
    } else if (res.decision.kind == ReplyDecisionKind::DeferReply) {
        reply.status              = IntentionStatus::Deferred;
        reply.defer_started_at_ms = now;
        reply.defer_until_ms      = res.decision.defer_until_ms;
        reply.max_defer_ms        = res.decision.max_defer_ms;
        reply.defer_count         = 1;
    } else {
        reply.status = IntentionStatus::Dropped;
    }

    if (reply.linked_goal_id > 0) {
        std::unique_lock<std::mutex> boundary(exec_mtx_, std::defer_lock);
        if (in.work_command != WorkCommand::None) boundary.lock();
        if (!store_.transaction([&] {
            if (in.work_visibility == WorkVisibility::UserWork &&
                !store_.select_work(sid, reply.linked_goal_id)) return false;
            if (in.work_command != WorkCommand::None &&
                !apply_work_command_locked(in, store_.referenced_work(sid), now, res.work_confirmation)) return false;
            res.reply_intention_id = store_.create_intention(reply);
            return res.reply_intention_id > 0;
        })) {
            res.reply_intention_id = 0;
            if (in.work_command != WorkCommand::None) res.work_confirmation = "Perubahan pekerjaan gagal disimpan.";
            emit_log("Gagal menyimpan intention dan rujukan pekerjaan");
        }
    } else {
        res.reply_intention_id = store_.create_intention(reply);
    }

    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        const bool silent = (res.decision.kind == ReplyDecisionKind::NoReply);
        refresh_snapshot_locked(now, silent ? "diam" : "", nullptr, res.decision.reason, silent);
    }

    if (res.decision.kind == ReplyDecisionKind::DeferReply || res.work_intention_id > 0 || in.work_command != WorkCommand::None) {
        notify_wake();
    }
    return res;
}

bool CognitiveCore::mark_intention_fulfilled(int64_t intention_id) {
    if (!open_ || intention_id <= 0) return false;
    auto it = store_.get_intention(intention_id);
    if (!it) return false;
    it->status        = IntentionStatus::Fulfilled;
    it->updated_at_ms = now_epoch_ms();
    const bool saved = store_.update_intention(*it);
    if (saved && memory_activation_) memory_activation_->release_intention_frame(intention_id);
    return saved;
}

int64_t CognitiveCore::create_user_goal(const std::string& title,
                                        const std::string& description,
                                        float importance,
                                        const std::string& topic_id,
                                        const std::string& workspace_root,
                                        int64_t deadline_ms,
                                        const std::string& session_id) {
    if (!open_ || title.empty()) return 0;
    const int64_t now = now_epoch_ms();
    const auto est    = estimator_.estimate_initial(title, description, topic_id);

    GoalTask g;
    g.title          = title;
    g.description    = description;
    g.topic_id       = topic_id;
    g.workspace_root = !workspace_root.empty() ? workspace_root : cfg_.default_workspace_root;
    g.source         = GoalSource::UserRequest;
    g.status         = GoalStatus::Open;
    g.importance     = std::clamp(importance, 0.0f, 1.0f);
    g.ease           = est.ease;
    g.difficulty     = est.difficulty;
    g.max_steps      = cfg_.default_max_steps;
    g.deadline_ms    = deadline_ms;
    g.created_at_ms  = now;
    g.updated_at_ms  = now;
    int64_t gid = 0;
    if (!store_.transaction([&] {
        gid = store_.create_goal(g);
        if (!gid) return false;
        AgendaIntention work;
        work.session_id     = session_id.empty() ? "default" : session_id;
        work.kind           = IntentionKind::AdvanceGoal;
        work.linked_goal_id = gid;
        work.cue_text       = title;
        work.urgency        = std::clamp(importance, 0.25f, 0.90f);
        work.ease_snapshot  = est.ease;
        work.status         = IntentionStatus::Active;
        work.created_at_ms  = now;
        work.updated_at_ms  = now;
        return store_.create_intention(work) && store_.select_work(work.session_id, gid);
    })) return 0;
    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now);
    }
    notify_wake();
    return gid;
}

int64_t CognitiveCore::create_curiosity_goal(const std::string& query,
                                             const std::string& topic_id,
                                             const std::string& workspace_root,
                                             const std::string& session_id,
                                             int64_t max_defer_ms) {
    if (!open_ || query.empty()) return 0;
    std::string key;
    key.reserve(query.size());
    bool last_space = true;
    for (unsigned char c : query) {
        if (std::isalnum(c) || c >= 0x80) {
            key.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
            last_space = false;
        } else if (!last_space) {
            key.push_back(' ');
            last_space = true;
        }
    }
    while (!key.empty() && key.back() == ' ') key.pop_back();
    if (key.empty()) return 0;

    const int64_t now = now_epoch_ms();
    constexpr int64_t kDedupWindowMs = 24LL * 60 * 60 * 1000;
    for (const auto& prior : store_.list_goals(false)) {
        if (!prior.metadata.value("curiosity", false) || prior.metadata.value("curiosity_key", std::string{}) != key) continue;
        if (prior.status == GoalStatus::Blocked) return 0;
        if (!prior.is_terminal()) return prior.goal_id;
        if (now - prior.updated_at_ms < kDedupWindowMs) return 0;
    }

    const std::string sid = session_id.empty() ? cfg_.default_session_id : session_id;
    const std::string title = "Cari bukti untuk: " + query;
    const auto estimate = estimator_.estimate_initial(title, query, topic_id);
    const nlohmann::json planner = {
        {"version", 1}, {"goal", "Temukan bukti yang dapat menjawab gap pengetahuan tanpa mengarang."},
        {"methods", nlohmann::json::array({
            {{"id", "reformulated_memory_search"}, {"tier", "tier3"},
             {"when", "Informasi mungkin tersimpan dengan istilah atau nama lain."},
             {"dispatch", "Cari ulang memori untuk pertanyaan berikut dengan kueri dan sinonim terpilih: " + query + ". Kembalikan hanya record relevan; jika kosong, lanjutkan ke metode sumber lokal."}},
            {{"id", "local_workspace_search"}, {"tier", "tier3"},
             {"when", "Pertanyaan terkait proyek, kode, konfigurasi, dokumen, atau materi yang mungkin ada di workspace."},
             {"dispatch", "Cari bukti di workspace lokal yang relevan dengan pertanyaan: " + query + ". Gunakan fs_list, fs_grep, dan fs_read seperlunya; sertakan path dan kutipan/ringkasan bukti. Jika tidak ditemukan, laporkan gap tanpa menebak."}},
            {{"id", "ask_user_context"}, {"tier", "tier1"},
             {"when", "Jawaban bergantung pada pengalaman, maksud, preferensi, atau konteks pribadi pengguna."},
             {"dispatch", "Tanyakan satu hal paling spesifik kepada pengguna untuk menutup gap ini: " + query}}
        })}
    };

    GoalTask goal;
    goal.title = title;
    goal.description = "Intention curiosity untuk mencari jawaban berbukti bagi pertanyaan: " + query;
    goal.success_criteria = "Delegasikan metode yang sesuai dan kembalikan jawaban dengan sumber/bukti atau nyatakan bahwa sumber tidak ditemukan.";
    goal.topic_id = topic_id;
    goal.workspace_root = workspace_root.empty() ? cfg_.default_workspace_root : workspace_root;
    goal.source = GoalSource::SystemReflection;
    goal.role = GoalRole::ReasoningPlan;
    goal.return_target = ReturnTarget::Tier1;
    goal.work_visibility = WorkVisibility::TurnTask;
    goal.importance = 0.58f;
    goal.ease = estimate.ease;
    goal.difficulty = estimate.difficulty;
    goal.max_steps = std::max(3, cfg_.default_max_steps);
    goal.metadata["curiosity"] = true;
    goal.metadata["curiosity_key"] = key;
    goal.metadata["curiosity_query"] = query;
    goal.metadata["curiosity_planner"] = planner;
    goal.metadata["intent_text"] = query;
    goal.step_count = 1;
    goal.created_at_ms = goal.updated_at_ms = now;

    int64_t goal_id = 0;
    const bool created = store_.transaction([&] {
        goal_id = store_.create_goal(goal);
        if (goal_id <= 0) return false;
        AgendaIntention curiosity;
        curiosity.session_id = sid;
        curiosity.kind = IntentionKind::Curiosity;
        curiosity.linked_goal_id = goal_id;
        curiosity.cue_text = query;
        curiosity.action_hint = "Pilih satu metode dari curiosity_planner dan delegasikan; jangan menyusun ulang planner.";
        curiosity.urgency = 0.60f;
        curiosity.ease_snapshot = estimate.ease;
        curiosity.payload = {{"curiosity_key", key}, {"planner", planner}};
        curiosity.created_at_ms = curiosity.updated_at_ms = now;
        if (store_.create_intention(curiosity) <= 0) return false;
        if (!store_.append_step({0, goal_id, 1, "PLANNER_READY", "", planner.dump(),
                                 "Planner curiosity siap: metode memory recall, pencarian workspace lokal, dan tanya pengguna bila perlu konteks pribadi.", true, now})) return false;

        AgendaIntention reply;
        reply.session_id = sid;
        reply.kind = IntentionKind::ReplyUser;
        reply.linked_goal_id = goal_id;
        reply.cue_text = query;
        reply.urgency = 0.70f;
        reply.social_expectation = 0.75f;
        reply.ease_snapshot = estimate.ease;
        reply.status = IntentionStatus::Deferred;
        reply.defer_started_at_ms = now;
        reply.defer_until_ms = now + std::min<int64_t>(5000, std::max<int64_t>(1000, max_defer_ms));
        reply.max_defer_ms = std::max<int64_t>(1000, max_defer_ms);
        reply.defer_count = 1;
        reply.decision_reason = "curiosity_goal_followup";
        reply.created_at_ms = reply.updated_at_ms = now;
        return store_.create_intention(reply) > 0;
    });
    if (!created) return 0;
    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now);
    }
    notify_wake();
    return goal_id;
}

int64_t CognitiveCore::schedule_maintenance(const std::string& hint,
                                            float urgency,
                                            const std::string& session_id) {
    if (!open_) return 0;
    const int64_t now = now_epoch_ms();
    AgendaIntention m;
    m.session_id    = session_id.empty() ? "default" : session_id;
    m.kind          = IntentionKind::MaintainMemory;
    m.action_hint   = hint;
    m.urgency       = std::clamp(urgency, 0.0f, 1.0f);
    m.ease_snapshot = 0.80f;
    m.status        = IntentionStatus::Active;
    m.created_at_ms = now;
    m.updated_at_ms = now;
    const int64_t id = store_.create_intention(m);
    if (id > 0) notify_wake();
    return id;
}

bool CognitiveCore::reserve_tool_write(GoalTask& goal, const std::string& name) {
    auto spec = tools_.find(name);
    if (!spec || spec->risk_tier == ToolRiskTier::ReadOnly) return true;
    // An interrupted process leaves this goal blocked for reconciliation instead of replaying a write.
    goal.status = GoalStatus::Blocked;
    goal.metadata["tool_in_flight"] = name;
    return store_.update_goal(goal);
}

bool CognitiveCore::record_tool_result(GoalTask& goal, const GoalStep& step) {
    goal.metadata.erase("tool_in_flight");
    goal.metadata.erase("pending_approval");
    goal.status = GoalStatus::InProgress;
    goal.step_count = step.step_index;
    goal.updated_at_ms = step.created_at_ms;
    return store_.transaction([&] { return store_.append_step(step) && store_.update_goal(goal); });
}

bool CognitiveCore::approve_goal(int64_t goal_id, std::string& message_out) {
    std::lock_guard<std::mutex> lock(exec_mtx_);
    if (!open_) return false;
    auto g = store_.get_goal(goal_id);
    if (!g || g->status != GoalStatus::WaitingApproval) {
        message_out = "Goal #" + std::to_string(goal_id) + " tidak sedang menunggu izin.";
        return false;
    }
    if (!g->metadata.contains("pending_approval") || !g->metadata["pending_approval"].is_object()) {
        message_out = "Metadata pending_approval tidak ditemukan.";
        return false;
    }

    const std::string tname = g->metadata["pending_approval"].value("tool_name", "");
    const std::string targs = g->metadata["pending_approval"].value("tool_args", "");

    AgendaIntention activation_intention;
    activation_intention.linked_goal_id = goal_id;
    for (const auto& candidate : store_.list_intentions(true)) {
        if (candidate.linked_goal_id == goal_id &&
            (candidate.kind == IntentionKind::AdvanceGoal || candidate.kind == IntentionKind::Curiosity)) {
            activation_intention = candidate;
            break;
        }
    }
    auto profile = g->assigned_agent.empty() ? std::optional<AgentProfile>(agents_.find_for_capability(g->required_capability))
                                             : agents_.find_by_id(g->assigned_agent);
    auto ancestor = g;
    std::unordered_set<int64_t> ancestors;
    while (ancestor) {
        if (!ancestors.insert(ancestor->goal_id).second) {
            message_out = "Siklus pada induk goal.";
            return false;
        }
        if (ancestor->metadata.value("work_paused", false)) {
            message_out = "Pekerjaan sedang ditunda.";
            return false;
        }
        ancestor = store_.get_goal(ancestor->parent_goal_id);
    }
    const int64_t now = now_epoch_ms();
    const AgentProfile denied_profile{};
    const auto exec = execute_atomic_intent_locked(activation_intention, *g,
        profile ? *profile : denied_profile, tname, targs, g->success_criteria, now, true);
    if (exec.blocked) {
        GoalStep blocked{0, g->goal_id, g->step_count + 1, "TOOL_BLOCKED", tname, targs,
                         exec.observation.outcome_summary, false, now};
        g->step_count = blocked.step_index;
        g->status = GoalStatus::InProgress;
        g->metadata.erase("pending_approval");
        g->updated_at_ms = now;
        (void)store_.transaction([&] { return store_.append_step(blocked) && store_.update_goal(*g); });
        message_out = "Aksi tidak dapat dijalankan: " + exec.observation.outcome_summary;
        return false;
    }
    if (!exec.executed) {
        message_out = "AtomicIntent tidak dapat dieksekusi.";
        return false;
    }

    GoalStep step;
    step.goal_id = g->goal_id;
    step.step_index = g->step_count + 1;
    step.action_kind = "TOOL";
    step.tool_name = tname;
    step.tool_args = targs;
    step.observation_summary = exec.succeeded ? exec.observation.outcome_summary
        : "ERROR: " + exec.observation.outcome_summary;
    step.succeeded = exec.succeeded;
    step.created_at_ms = now;
    if (!record_tool_result(*g, step)) {
        message_out = "Gagal menyimpan hasil eksekusi tool.";
        return false;
    }

    message_out = "Diizinkan & dijalankan (" + tname + "): " + (exec.succeeded ? "OK" : exec.observation.outcome_summary);
    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now);
    }
    notify_wake();
    return true;
}

bool CognitiveCore::deny_goal(int64_t goal_id, const std::string& reason) {
    std::lock_guard<std::mutex> lock(exec_mtx_);
    if (!open_) return false;
    auto g = store_.get_goal(goal_id);
    if (!g || g->status != GoalStatus::WaitingApproval) return false;

    const int64_t now = now_epoch_ms();
    GoalStep step;
    step.goal_id             = g->goal_id;
    step.step_index          = g->step_count + 1;
    step.action_kind         = "TOOL";
    step.tool_name           = g->metadata.contains("pending_approval")
                                   ? g->metadata["pending_approval"].value("tool_name", "")
                                   : "";
    step.observation_summary = "DITOLAK USER: " + (reason.empty() ? "tidak diizinkan" : reason);
    step.succeeded           = false;
    step.created_at_ms       = now;
    (void)store_.append_step(step);

    g->status        = GoalStatus::InProgress; // beri kesempatan worker mencari cara lain
    g->updated_at_ms = now;
    g->metadata.erase("pending_approval");
    (void)store_.update_goal(*g);

    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now);
    }
    notify_wake();
    return true;
}

bool CognitiveCore::cancel_goal(int64_t goal_id) {
    std::lock_guard<std::mutex> lock(exec_mtx_);
    if (!open_) return false;
    auto g = store_.get_goal(goal_id);
    if (!g) return false;
    const int64_t now = now_epoch_ms();
    g->status        = GoalStatus::Abandoned;
    g->updated_at_ms = now;
    (void)store_.update_goal(*g);

    for (auto it : store_.list_intentions(true)) {
        if (it.linked_goal_id == goal_id &&
            (it.kind == IntentionKind::AdvanceGoal || it.kind == IntentionKind::Curiosity)) {
            it.status        = IntentionStatus::Dropped;
            it.updated_at_ms = now;
            (void)store_.update_intention(it);
            if (memory_activation_) memory_activation_->release_intention_frame(it.intention_id);
        }
    }
    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now);
    }
    return true;
}

StepOutcome CognitiveCore::execute_deferred_reply(AgendaIntention& it,
                                                  bool forced_by_timeout,
                                                  int64_t now_ms,
                                                  const std::shared_ptr<std::atomic<bool>>& abort_sig) {
    StepOutcome out;
    out.intention_id      = it.intention_id;
    out.goal_id           = it.linked_goal_id;
    out.forced_by_timeout = forced_by_timeout;

    std::string progress = build_progress_summary_for_reply(store_, it.linked_goal_id);
    if (forced_by_timeout) {
        progress = "[BATAS WAKTU TUNDA TERCAPAI — segera kabari user progres saat ini]\n" + progress;
    }

    bool cancelled = false;
    std::string reply_text;
    if (deferred_reply_fn_) {
        reply_text = deferred_reply_fn_(it, progress, abort_sig, cancelled);
    } else {
        reply_text = progress.empty()
                         ? ("Menanggapi pesan sebelumnya: " + it.cue_text)
                         : progress;
    }

    if (cancelled || abort_sig->load(std::memory_order_acquire)) {
        out.preempted = true;
        return out;
    }

    it.status        = IntentionStatus::Fulfilled;
    it.updated_at_ms = now_ms;
    (void)store_.update_intention(it);

    ProactiveOutboxItem msg;
    msg.session_id     = it.session_id;
    msg.event_type     = "deferred_reply";
    msg.linked_goal_id = it.linked_goal_id;
    msg.message        = reply_text;
    msg.payload        = {{"intention_id", it.intention_id}, {"forced_by_timeout", forced_by_timeout}};
    msg.created_at_ms  = now_ms;
    emit_outbox(msg);

    out.executed = true;
    out.summary  = "deferred_reply delivered intention=#" + std::to_string(it.intention_id);
    return out;
}

bool CognitiveCore::on_goal_terminal_locked(const GoalTask& goal, AgendaIntention& intention,
                                            int64_t now, const GoalStep* step) {
    std::vector<ProactiveOutboxItem> notifications;
    intention.status = IntentionStatus::Fulfilled;
    intention.updated_at_ms = now;
    bool saved = store_.transaction([&] {
        if (!store_.update_goal(goal) || !store_.update_intention(intention)) return false;
        if (step && !store_.append_step(*step)) return false;
        if ((goal.parent_goal_id == 0 && goal.return_target != ReturnTarget::Tier2) ||
            goal.return_target == ReturnTarget::Tier1)
            wake_deferred_replies_for_goal(goal.goal_id, now);
        if (auto h = store_.get_handoff_for_goal(goal.goal_id)) {
            h->status = goal.status == GoalStatus::Achieved ? "completed" : "failed";
            h->output_artifacts = {goal.result_summary};
            h->updated_at_ms = now;
            if (!store_.update_handoff(*h)) return false;
        }
        if (goal.status == GoalStatus::Failed) {
            for (auto dep : store_.list_goals(true)) {
                if (std::find(dep.depends_on.begin(), dep.depends_on.end(), goal.goal_id) == dep.depends_on.end()) continue;
                dep.status = GoalStatus::Blocked;
                dep.updated_at_ms = now;
                if (!store_.update_goal(dep)) return false;
                notifications.push_back({0, intention.session_id, "goal_blocked", dep.goal_id, "Prasyarat gagal: " + goal.title, {}, false, now});
            }
        }
        auto parent = store_.get_goal(goal.parent_goal_id);
        if (!parent || parent->status != GoalStatus::WaitingChildren) return true;
        std::string summary;
        for (const auto& child : store_.list_goals(false, parent->goal_id)) {
            if (!child.is_terminal()) return true;
            summary += child.title + " (" + goal_status_name(child.status) + "): " + child.result_summary + "\n";
        }
        parent->status = GoalStatus::InProgress;
        parent->updated_at_ms = now;
        if (!store_.append_step({0, parent->goal_id, ++parent->step_count, "JOIN", "", "", summary, true, now})) return false;
        if (!store_.update_goal(*parent)) return false;
        for (auto it : store_.list_intentions(true)) {
            if (it.linked_goal_id != parent->goal_id ||
                (it.kind != IntentionKind::AdvanceGoal && it.kind != IntentionKind::Curiosity)) continue;
            it.status = IntentionStatus::Active;
            it.updated_at_ms = it.defer_until_ms = now;
            if (!store_.update_intention(it)) return false;
        }
        return true;
    });
    if (saved) {
        if (memory_activation_) memory_activation_->release_intention_frame(intention.intention_id);
        for (const auto& item : notifications) emit_outbox(item);
        if (persist_execution_episode_fn_) {
            const auto observations = store_.list_observations(goal.goal_id, 20);
            if (goal.parent_goal_id == 0 || !observations.empty()) {
                const auto steps = store_.list_steps(goal.goal_id, 20);
                const auto draft = ExperienceProcessor::build_execution_episode(goal, steps, observations, now);
                const auto episode_id = persist_execution_episode_fn_(draft);
                if (!episode_id.empty()) (void)schedule_reflection(goal.goal_id, episode_id, intention.session_id);
            }
        }
    }
    return saved;
}

bool CognitiveCore::materialize_plan_children_locked(GoalTask& parent, const ParsedGoalPlan& plan,
                                                      const AgendaIntention& parent_it, int64_t now_ms,
                                                      std::string& summary_out) {
    if (plan.subgoals.empty()) return false;
    std::vector<int64_t> children;
    std::ostringstream summary;
    const bool ok = store_.transaction([&] {
        estimator_.escalate_on_branch(parent, static_cast<int>(plan.subgoals.size()));
        parent.status = GoalStatus::WaitingChildren;
        parent.step_count += 1;
        parent.updated_at_ms = now_ms;
        if (!store_.update_goal(parent)) return false;
        for (const auto& spec : plan.subgoals) {
            GoalTask child;
            child.parent_goal_id = parent.goal_id;
            child.title = child.success_criteria = spec.title;
            child.description = parent.description;
            child.topic_id = parent.topic_id;
            child.workspace_root = parent.workspace_root;
            child.importance = parent.importance;
            child.required_capability = spec.capability;
            child.source = GoalSource::SubGoal;
            child.role = (spec.capability == "planner" || spec.capability == "reasoning")
                             ? GoalRole::ReasoningPlan : GoalRole::SingleTask;
            child.return_target = ReturnTarget::Tier2;
            child.work_visibility = parent.work_visibility;
            child.max_steps = std::max(1, parent.max_steps - 1);
            child.ease = estimator_.estimate_initial(spec.title, "", parent.topic_id).ease;
            child.created_at_ms = child.updated_at_ms = now_ms;
            for (const size_t dependency : spec.after) {
                if (dependency == 0 || dependency > children.size()) return false;
                child.depends_on.push_back(children[dependency - 1]);
            }
            const auto child_id = store_.create_goal(child);
            if (child_id <= 0) return false;
            children.push_back(child_id);
            TaskHandoff handoff;
            handoff.goal_id = child_id;
            handoff.from_agent = "reasoning";
            handoff.to_capability = spec.capability;
            handoff.objective = spec.title;
            handoff.success_criteria = spec.title;
            handoff.created_at_ms = handoff.updated_at_ms = now_ms;
            if (!store_.create_handoff(handoff)) return false;
            AgendaIntention task;
            task.session_id = parent_it.session_id;
            task.kind = IntentionKind::AdvanceGoal;
            task.linked_goal_id = child_id;
            task.cue_text = spec.title;
            task.urgency = parent_it.urgency;
            task.ease_snapshot = child.ease;
            task.created_at_ms = task.updated_at_ms = now_ms;
            if (!store_.create_intention(task)) return false;
            summary << " #" << child_id << " " << spec.title;
        }
        GoalStep step{0, parent.goal_id, parent.step_count, "PLAN", "", "", summary.str(), true, now_ms};
        if (!store_.append_step(step)) return false;
        auto intention = store_.get_intention(parent_it.intention_id);
        if (!intention) return false;
        intention->status = IntentionStatus::Fulfilled;
        intention->updated_at_ms = now_ms;
        return store_.update_intention(*intention);
    });
    summary_out = summary.str();
    return ok;
}

StepOutcome CognitiveCore::execute_reasoning_step(AgendaIntention& it, GoalTask& goal,
        const CognitiveTraits& traits, int64_t now_ms,
        const std::shared_ptr<std::atomic<bool>>& abort_sig) {
    StepOutcome out;
    out.intention_id = it.intention_id;
    out.goal_id = goal.goal_id;
    const auto decide = reasoning_decide_fn_ ? reasoning_decide_fn_ : worker_decide_fn_;
    if (!decide) { out.summary = "reasoning_decide_fn belum dipasang"; return out; }
    auto profile = goal.assigned_agent.empty() ? std::optional<AgentProfile>(agents_.find_for_capability(goal.required_capability))
                                               : agents_.find_by_id(goal.assigned_agent);
    const auto capabilities = profile ? profile->capabilities : std::vector<std::string>{"general", "researcher", "coder", "critic"};
    const auto steps = store_.list_steps(goal.goal_id, 5);
    std::string user = build_worker_user_prompt(goal, steps);
    const std::string memory_query = goal.title + " " + goal.description;
    auto memory_context = prepare_step_memory(it, goal,
        ::simulacrum::cognitive::RecallOperationKind::Plan, "planner", memory_query, "", now_ms);
    if (!memory_context.text.empty()) user += "\n[MEMORI RELEVAN]\n" + memory_context.text;
    if (goal.metadata.contains("intent_text") && goal.metadata["intent_text"].is_string())
        user += "\nMaksud tugas: " + goal.metadata["intent_text"].get<std::string>();
    if (goal.metadata.value("curiosity", false) && goal.metadata.contains("curiosity_planner")) {
        user += "\n[PLANNER CURIOSITY SIAP]\nPilih tepat satu metode yang sesuai dari planner berikut dan serahkan melalui ACTION: INTENT ke Tier 3. Gunakan ACTION: ASK_USER hanya bila metode membutuhkan konteks pribadi pengguna. Planner ini sudah disusun; jangan membuat subgoal/planner baru.\n";
        user += goal.metadata["curiosity_planner"].dump(2);
        std::vector<std::string> attempted_methods;
        for (const auto& step : steps) {
            if (step.action_kind == "INTENT" && !step.tool_args.empty()) attempted_methods.push_back(step.tool_args);
        }
        if (!attempted_methods.empty()) {
            user += "\nMetode yang sudah dicoba; jangan ulangi kecuali hasilnya menunjukkan kueri/metode sebelumnya salah:\n";
            for (const auto& method : attempted_methods) user += "- " + method + "\n";
        }
    }
    bool cancelled = false;
    std::string error;
    const auto grammar = cfg_.reasoning_use_gbnf ? WorkerActionParser::gbnf_grammar(ActionProtocolMode::ReasoningTier2, capabilities) : "";
    const auto raw = decide(reasoning_system_prompt(capabilities), user, grammar, abort_sig, cancelled, error);
    if (cancelled || abort_sig->load(std::memory_order_acquire)) { out.preempted = true; return out; }
    if (!error.empty()) {
        it.status = IntentionStatus::Deferred; it.defer_until_ms = now_ms + 5000; it.updated_at_ms = now_ms;
        (void)store_.update_intention(it); out.summary = "reasoning error: " + error; return out;
    }
    const auto action = WorkerActionParser::parse(raw, capabilities);
    if (action.kind == WorkerActionKind::Intent) {
        const auto resolved = intent_resolve_fn_ ? intent_resolve_fn_(action.intent_text, "tier2", goal) : ResolvedToolIntent{};
        int64_t child_id = 0;
        const bool dispatched = store_.transaction([&] {
            goal.status = GoalStatus::WaitingChildren;
            goal.step_count += 1;
            goal.updated_at_ms = now_ms;
            if (!store_.update_goal(goal)) return false;
            GoalTask child;
            child.parent_goal_id = goal.goal_id;
            child.title = action.intent_text;
            child.description = goal.description;
            child.success_criteria = "Selesaikan tugas tunggal dan kembalikan hasil.";
            child.topic_id = goal.topic_id;
            child.workspace_root = goal.workspace_root;
            child.required_capability = goal.metadata.value("curiosity", false) ? "researcher" : "general";
            if (goal.metadata.value("curiosity", false)) child.assigned_agent = "researcher";
            child.source = GoalSource::SubGoal;
            child.status = GoalStatus::Open;
            child.role = GoalRole::SingleTask;
            child.return_target = ReturnTarget::Tier2;
            child.work_visibility = goal.work_visibility;
            child.importance = goal.importance;
            child.max_steps = std::max(1, std::min(4, goal.max_steps - goal.step_count));
            child.metadata["intent_text"] = action.intent_text;
            if (goal.metadata.value("curiosity", false)) {
                child.metadata["curiosity"] = true;
                child.metadata["curiosity_query"] = goal.metadata.value("curiosity_query", goal.title);
                child.metadata["curiosity_method"] = action.intent_text;
            }
            if (resolved.matched) {
                child.metadata["resolved_tool"] = resolved.tool_name;
                child.metadata["resolved_args"] = resolved.tool_args;
                child.metadata["resolver_notes"] = resolved.notes;
                child.metadata["args_ready"] = resolved.args_ready;
                child.metadata["needs_llm"] = resolved.needs_llm;
            }
            child.created_at_ms = child.updated_at_ms = now_ms;
            child_id = store_.create_goal(child);
            if (!child_id) return false;
            TaskHandoff handoff;
            handoff.goal_id = child_id; handoff.from_agent = "reasoning";
            handoff.to_capability = child.required_capability; handoff.objective = action.intent_text;
            handoff.success_criteria = child.success_criteria;
            handoff.created_at_ms = handoff.updated_at_ms = now_ms;
            if (!store_.create_handoff(handoff)) return false;
            AgendaIntention child_it;
            child_it.session_id = it.session_id; child_it.kind = IntentionKind::AdvanceGoal;
            child_it.linked_goal_id = child_id; child_it.cue_text = action.intent_text;
            child_it.urgency = it.urgency; child_it.ease_snapshot = child.ease;
            child_it.created_at_ms = child_it.updated_at_ms = now_ms;
            if (!store_.create_intention(child_it)) return false;
            GoalStep step{0, goal.goal_id, goal.step_count, "INTENT", "", action.intent_text,
                          "Dispatch Tier 3 #" + std::to_string(child_id), true, now_ms};
            if (!store_.append_step(step)) return false;
            auto current = store_.get_intention(it.intention_id);
            if (!current) return false;
            current->status = IntentionStatus::Fulfilled;
            current->updated_at_ms = now_ms;
            return store_.update_intention(*current);
        });
        out.executed = dispatched;
        out.summary = dispatched ? "reasoning dispatched intent #" + std::to_string(child_id)
                                 : "failed to dispatch reasoning intent";
        return out;
    }
    if (action.kind == WorkerActionKind::Plan && action.plan) {
        std::string summary;
        out.executed = materialize_plan_children_locked(goal, *action.plan, it, now_ms, summary);
        out.summary = out.executed ? "reasoning planned:" + summary : "failed to materialize plan";
        return out;
    }
    if (action.kind == WorkerActionKind::Sleep) {
        it.status = IntentionStatus::Deferred; it.defer_started_at_ms = now_ms;
        it.defer_until_ms = now_ms + static_cast<int64_t>(action.sleep_sec) * 1000;
        it.max_defer_ms = std::max(it.defer_until_ms - now_ms, traits.default_task_max_defer_ms);
        it.updated_at_ms = now_ms; (void)store_.update_intention(it);
        out.executed = true; out.summary = "reasoning sleep"; return out;
    }
    if (action.kind == WorkerActionKind::AskUser) {
        suspend_goal_for_user(store_, goal, it, action.text, now_ms);
        emit_outbox({0, it.session_id, "ask_user", goal.goal_id, action.text, {}, false, now_ms});
        out.executed = true; out.summary = "reasoning asks user"; return out;
    }
    const bool achieved = action.kind == WorkerActionKind::Complete;
    if (!achieved && action.kind != WorkerActionKind::Fail) { out.summary = "invalid reasoning output"; return out; }
    goal.status = achieved ? GoalStatus::Achieved : GoalStatus::Failed;
    goal.result_summary = action.text; goal.step_count += 1; goal.updated_at_ms = now_ms;
    GoalStep step{0, goal.goal_id, goal.step_count, achieved ? "COMPLETE" : "FAIL", "", "", action.text, achieved, now_ms};
    if (!on_goal_terminal_locked(goal, it, now_ms, &step)) { out.summary = "failed to persist reasoning result"; return out; }
    if (achieved && memory_persist_fn_) memory_persist_fn_(goal, action.text, store_.list_steps(goal.goal_id, 100));
    (void)estimator_.record_outcome(goal, std::max<int64_t>(0, now_ms - goal.created_at_ms));
    if (goal.return_target == ReturnTarget::Tier1 && goal.work_visibility == WorkVisibility::TurnTask)
        wake_deferred_replies_for_goal(goal.goal_id, now_ms);
    if (should_emit_goal_update_outbox(goal)) emit_outbox({0, it.session_id, "goal_update", goal.goal_id,
        "Goal #" + std::to_string(goal.goal_id) + (achieved ? " selesai: " : " gagal: ") + action.text,
        {{"status", achieved ? "achieved" : "failed"}}, false, now_ms});
    out.executed = true; out.summary = achieved ? "reasoning complete" : "reasoning failed"; return out;
}

StepOutcome CognitiveCore::execute_single_task_step(AgendaIntention& it, GoalTask& goal, int64_t now_ms,
        const std::shared_ptr<std::atomic<bool>>& abort_sig) {
    StepOutcome out; out.intention_id = it.intention_id; out.goal_id = goal.goal_id;
    if (goal.step_count >= goal.max_steps) {
        goal.status = GoalStatus::Failed;
        goal.result_summary = "Mencapai batas langkah tugas tunggal (" + std::to_string(goal.max_steps) + ")";
        goal.updated_at_ms = now_ms;
        if (!on_goal_terminal_locked(goal, it, now_ms)) { out.summary = "Gagal menyimpan status terminal"; return out; }
        out.executed = true; out.summary = goal.result_summary; return out;
    }
    const std::string intent = goal.metadata.value("intent_text", goal.title);
    auto resolved = ResolvedToolIntent{};
    if (goal.metadata.contains("resolved_tool")) {
        resolved.matched = true;
        resolved.tool_name = goal.metadata.value("resolved_tool", std::string{});
        resolved.tool_args = goal.metadata.value("resolved_args", std::string{});
        resolved.notes = goal.metadata.value("resolver_notes", std::string{});
        resolved.args_ready = goal.metadata.value("args_ready", false);
        resolved.needs_llm = goal.metadata.value("needs_llm", false);
    } else if (intent_resolve_fn_) {
        const auto origin = goal.return_target == ReturnTarget::Tier2 ? "tier2" : "tier1";
        resolved = intent_resolve_fn_(intent, origin, goal);
    }
    auto step_memory = prepare_step_memory(it, goal,
        ::simulacrum::cognitive::RecallOperationKind::Execute, "tool", intent, "", now_ms);
    if (resolved.matched && resolved.args_ready && !resolved.needs_llm && !resolved.tool_name.empty()) {
        auto profile = goal.assigned_agent.empty() ? std::optional<AgentProfile>(agents_.find_for_capability(goal.required_capability))
                                                   : agents_.find_by_id(goal.assigned_agent);
        const AgentProfile denied_profile{};
        auto exec = execute_atomic_intent_locked(it, goal, profile ? *profile : denied_profile,
            resolved.tool_name, resolved.tool_args, goal.success_criteria, now_ms);
        if (exec.needs_approval) {
            goal.status = GoalStatus::WaitingApproval;
            goal.metadata["pending_approval"] = {{"tool_name", resolved.tool_name}, {"tool_args", resolved.tool_args}};
            goal.updated_at_ms = now_ms;
            (void)store_.update_goal(goal);
            emit_outbox({0, it.session_id, "approval_request", goal.goal_id,
                         "Goal #" + std::to_string(goal.goal_id) + " meminta izin menjalankan " + resolved.tool_name,
                         {{"tool_name", resolved.tool_name}, {"tool_args", resolved.tool_args}}, false, now_ms});
            out.executed = true; out.summary = "tier3 waiting approval"; return out;
        }
        const auto summary = exec.succeeded ? exec.observation.outcome_summary
            : (exec.observation.error_kind.empty() ? exec.observation.outcome_summary
               : "ERROR: " + exec.observation.outcome_summary);
        GoalStep step{0, goal.goal_id, goal.step_count + 1,
                      exec.blocked ? "TOOL_BLOCKED" : "TOOL", resolved.tool_name,
                      resolved.tool_args, summary, exec.succeeded, now_ms};
        if (exec.succeeded) {
            goal.step_count += 1; goal.status = GoalStatus::Achieved;
            goal.result_summary = exec.observation.outcome_summary; goal.updated_at_ms = now_ms;
            goal.metadata.erase("tool_in_flight");
            goal.metadata.erase("pending_approval");
            auto latest = store_.get_intention(it.intention_id).value_or(it);
            if (!on_goal_terminal_locked(goal, latest, now_ms, &step)) { out.summary = "cannot complete task"; return out; }
            (void)estimator_.record_outcome(goal, std::max<int64_t>(0, now_ms - goal.created_at_ms));
            if (should_emit_goal_update_outbox(goal)) emit_outbox({0, it.session_id, "goal_update", goal.goal_id,
                "Goal #" + std::to_string(goal.goal_id) + " selesai: " + goal.result_summary,
                {{"status", "achieved"}}, false, now_ms});
            out.executed = true; out.summary = "tier3 atomic tool completed"; return out;
        }
        out.executed = record_tool_result(goal, step);
        out.summary = exec.blocked ? "tier3 tool blocked" : "tier3 atomic tool failed";
        return out;
    }
    auto profile = goal.assigned_agent.empty() ? std::optional<AgentProfile>(agents_.find_for_capability(goal.required_capability))
                                               : agents_.find_by_id(goal.assigned_agent);
    const auto& worker = profile && profile->custom_worker_fn ? profile->custom_worker_fn : worker_decide_fn_;
    if (!profile || !worker) { out.summary = "Tier 3 worker unavailable"; return out; }
    const auto steps = store_.list_steps(goal.goal_id, 4);
    std::string user = build_worker_user_prompt(goal, steps);
    if (goal.metadata.value("curiosity", false)) {
        user += "\n[DELEGASI CURIOSITY]\nGunakan tool/sumber lokal yang tersedia untuk menjalankan metode ini. Hanya hasil tool yang benar-benar diamati boleh menjadi bukti; catat path/sumbernya. Jika tak ada bukti, kembalikan gap secara eksplisit dan jangan mengarang.\n";
    }
    if (!resolved.notes.empty()) user += "\nCatatan argumen: " + resolved.notes;
    if (!step_memory.text.empty()) user += "\n[MEMORI RELEVAN]\n" + step_memory.text;
    user += append_context_extras(store_, goal, *profile, now_ms);
    bool cancelled = false; std::string error;
    const auto raw = worker(single_task_system_prompt(agents_.render_filtered_tools_prompt(*profile, tools_), profile->role_instruction),
                            user, WorkerActionParser::gbnf_grammar(ActionProtocolMode::WorkerTier3), abort_sig, cancelled, error);
    if (cancelled || abort_sig->load(std::memory_order_acquire)) { out.preempted = true; return out; }
    if (!error.empty()) { it.status = IntentionStatus::Deferred; it.defer_until_ms = now_ms + 5000; it.updated_at_ms = now_ms;
        (void)store_.update_intention(it); out.summary = "tier3 worker error: " + error; return out; }
    const auto action = WorkerActionParser::parse(raw);
    if (action.kind == WorkerActionKind::Tool) {
        const auto atomic = execute_atomic_intent_locked(it, goal, *profile,
            action.tool_name, action.tool_args, goal.success_criteria, now_ms);
        if (atomic.needs_approval) {
            goal.status = GoalStatus::WaitingApproval;
            goal.metadata["pending_approval"] = {{"tool_name", action.tool_name}, {"tool_args", action.tool_args}};
            goal.updated_at_ms = now_ms;
            (void)store_.update_goal(goal);
            emit_outbox({0, it.session_id, "approval_request", goal.goal_id,
                         "Goal meminta izin menjalankan " + action.tool_name, {}, false, now_ms});
            out.executed = true; out.summary = "tier3 waiting approval"; return out;
        }
        const auto summary = atomic.succeeded ? atomic.observation.outcome_summary
            : (atomic.observation.error_kind.empty() ? atomic.observation.outcome_summary
               : "ERROR: " + atomic.observation.outcome_summary);
        GoalStep step{0, goal.goal_id, goal.step_count + 1,
            atomic.blocked ? "TOOL_BLOCKED" : "TOOL", action.tool_name, action.tool_args,
            summary, atomic.succeeded, now_ms};
        out.executed = record_tool_result(goal, step);
        out.summary = atomic.blocked ? "tier3 tool blocked"
            : (atomic.succeeded ? "tier3 tool execution" : "tier3 atomic tool failed");
        return out;
    }
    if (action.kind == WorkerActionKind::AskUser) {
        suspend_goal_for_user(store_, goal, it, action.text, now_ms);
        emit_outbox({0, it.session_id, "ask_user", goal.goal_id, action.text, {}, false, now_ms});
        out.executed = true; out.summary = "tier3 asks user"; return out; }
    if (action.kind != WorkerActionKind::Complete && action.kind != WorkerActionKind::Fail) {
        out.summary = "invalid Tier 3 action"; return out;
    }
    const bool achieved = action.kind == WorkerActionKind::Complete;
    goal.status = achieved ? GoalStatus::Achieved : GoalStatus::Failed; goal.result_summary = action.text;
    goal.step_count += 1; goal.updated_at_ms = now_ms;
    GoalStep step{0, goal.goal_id, goal.step_count, achieved ? "COMPLETE" : "FAIL", "", "", action.text, achieved, now_ms};
    out.executed = on_goal_terminal_locked(goal, it, now_ms, &step);
    out.summary = achieved ? "tier3 complete" : "tier3 failed";
    return out;
}

StepOutcome CognitiveCore::execute_goal_step(AgendaIntention& it,
                                             GoalTask& goal,
                                             const CognitiveTraits& traits,
                                             int64_t now_ms,
                                             const std::shared_ptr<std::atomic<bool>>& abort_sig) {
    if (goal.role == GoalRole::ReasoningPlan)
        return execute_reasoning_step(it, goal, traits, now_ms, abort_sig);
    if (goal.role == GoalRole::SingleTask)
        return execute_single_task_step(it, goal, now_ms, abort_sig);
    StepOutcome out;
    out.intention_id = it.intention_id;
    out.goal_id      = goal.goal_id;

    // 1. Batas langkah maksimum (anti-infinite goal)
    if (goal.step_count >= goal.max_steps) {
        goal.status         = GoalStatus::Failed;
        goal.result_summary = "Mencapai batas langkah maksimum (" + std::to_string(goal.max_steps) + ")";
        goal.updated_at_ms  = now_ms;
        if (!on_goal_terminal_locked(goal, it, now_ms)) {
            out.summary = "Gagal menyimpan status terminal";
            return out;
        }

        (void)estimator_.record_outcome(goal, std::max<int64_t>(0, now_ms - goal.created_at_ms));
        emit_outbox({0, it.session_id, "goal_update", goal.goal_id,
                     "Goal #" + std::to_string(goal.goal_id) + " berhenti: " + goal.result_summary,
                     {{"status", "failed"}}, false, now_ms});
        out.executed = true;
        out.summary  = goal.result_summary;
        return out;
    }

    auto profile = goal.assigned_agent.empty() ? std::optional<AgentProfile>(agents_.find_for_capability(goal.required_capability))
                                               : agents_.find_by_id(goal.assigned_agent);
    if (!profile) {
        out.summary = "Agen yang ditugaskan tidak tersedia";
        return out;
    }
    const auto& worker = profile->custom_worker_fn ? profile->custom_worker_fn : worker_decide_fn_;
    if (!worker) {
        out.summary = "worker_decide_fn belum dipasang";
        return out;
    }

    const auto recent_steps = store_.list_steps(goal.goal_id, 4);
    goal.assigned_agent = profile->agent_id;
    store_.update_goal(goal);
    const std::string sys_p = format_worker_prompt(agents_.render_filtered_tools_prompt(*profile, tools_))
                            + "\n" + profile->role_instruction;
    std::string usr_p = build_worker_user_prompt(goal, recent_steps);
    const std::string memory_query = goal.title + " " + goal.description;
    auto step_memory = prepare_step_memory(it, goal,
        ::simulacrum::cognitive::RecallOperationKind::Execute, "tool", memory_query, "", now_ms);
    if (!step_memory.text.empty()) usr_p += "\n[MEMORI RELEVAN]\n" + step_memory.text;
    auto root = std::optional<GoalTask>(goal);
    std::unordered_set<int64_t> branch{goal.goal_id};
    while (root && root->parent_goal_id && branch.insert(root->parent_goal_id).second)
        root = store_.get_goal(root->parent_goal_id);
    if (root && root->metadata.contains("work_revisions")) {
        for (const auto& revision : root->metadata.at("work_revisions")) {
            auto scope = revision.at("goal_id").get<int64_t>();
            if (branch.count(scope) || goal.goal_id == root->goal_id)
                usr_p += "\nRevisi pengguna untuk #" + std::to_string(scope) + ": " + revision.at("instruction").get<std::string>();
        }
    }
    if (auto h = store_.get_handoff_for_goal(goal.goal_id)) {
        h->status = "in_progress";
        h->to_agent = profile->agent_id;
        h->updated_at_ms = now_ms;
        store_.update_handoff(*h);
        usr_p += "\nObjective: " + h->objective + "\nSuccess: " + h->success_criteria;
        for (const auto& artifact : h->input_artifacts) usr_p += "\nInput: " + artifact;
    }
    for (auto dep : goal.depends_on) {
        if (auto h = store_.get_handoff_for_goal(dep))
            for (const auto& artifact : h->output_artifacts) usr_p += "\nInput: " + artifact;
    }

    bool cancelled = false;
    std::string llm_err;
    const std::string raw = worker(
        sys_p, usr_p, WorkerActionParser::gbnf_grammar(), abort_sig, cancelled, llm_err);

    if (cancelled || abort_sig->load(std::memory_order_acquire)) {
        out.preempted = true;
        return out;
    }
    if (!llm_err.empty()) {
        emit_log("worker_decide error: " + llm_err);
        it.status         = IntentionStatus::Deferred;
        it.defer_until_ms = now_ms + 5000;
        it.updated_at_ms  = now_ms;
        (void)store_.update_intention(it);
        out.summary = "worker error: " + llm_err;
        return out;
    }

    const auto act = WorkerActionParser::parse(raw);
    if (act.kind == WorkerActionKind::Invalid) {
        GoalStep bad{0, goal.goal_id, goal.step_count + 1, "INVALID", "", "",
                     "Output worker tidak valid", false, now_ms};
        (void)store_.append_step(bad);
        goal.step_count   += 1;
        goal.updated_at_ms = now_ms;
        (void)store_.update_goal(goal);
        out.executed = true;
        out.summary  = "invalid worker output";
        return out;
    }

    // 2. Eksekusi sesuai WorkerActionKind
    if (act.kind == WorkerActionKind::Tool) {
        // Anti-loop guard: tolak jika (tool_name, tool_args) identik dengan 2 langkah terakhir
        if (recent_steps.size() >= 2) {
            const auto& s1 = recent_steps[recent_steps.size() - 1];
            const auto& s2 = recent_steps[recent_steps.size() - 2];
            if (s1.action_kind == "TOOL" && s2.action_kind == "TOOL" &&
                s1.tool_name == act.tool_name && s2.tool_name == act.tool_name &&
                s1.tool_args == act.tool_args && s2.tool_args == act.tool_args) {
                goal.status         = GoalStatus::Blocked;
                goal.result_summary = "Terdeteksi pengulangan tool identik (" + act.tool_name + ")";
                goal.updated_at_ms  = now_ms;
                (void)store_.update_goal(goal);

                emit_outbox({0, it.session_id, "ask_user", goal.goal_id,
                             "Goal #" + std::to_string(goal.goal_id) + " terjebak loop pada tool " +
                             act.tool_name + ". Mohon arahan.",
                             {{"loop_detected", true}}, false, now_ms});
                out.executed = true;
                out.summary  = "anti_loop_guard triggered";
                return out;
            }
        }

        // A resumed worker can propose the interrupted write again. Return the committed
        // observation while it is still the most recent step for this exact operation.
        if (!recent_steps.empty()) {
            const auto& last = recent_steps.back();
            if (last.succeeded && goal.metadata.value("interrupted_write_step", -1) == last.step_index &&
                last.tool_name == act.tool_name && last.tool_args == act.tool_args) {
                GoalStep reused{0, goal.goal_id, goal.step_count + 1, "REUSE", last.tool_name, last.tool_args,
                                last.observation_summary, true, now_ms};
                goal.metadata["interrupted_write_step"] = reused.step_index;
                out.executed = record_tool_result(goal, reused);
                out.summary = out.executed ? "Hasil tool sebelumnya digunakan kembali" : "Gagal menyimpan hasil";
                return out;
            }
        }

        const auto atomic = execute_atomic_intent_locked(it, goal, *profile,
            act.tool_name, act.tool_args, goal.success_criteria, now_ms);
        if (atomic.needs_approval) {
            goal.status = GoalStatus::WaitingApproval;
            goal.metadata["pending_approval"] = {{"tool_name", act.tool_name}, {"tool_args", act.tool_args}};
            goal.updated_at_ms = now_ms;
            (void)store_.update_goal(goal);
            emit_outbox({0, it.session_id, "approval_request", goal.goal_id,
                         "Goal #" + std::to_string(goal.goal_id) + " meminta izin menjalankan " +
                         act.tool_name + " (" + act.tool_args + "). Gunakan /approve " + std::to_string(goal.goal_id),
                         {{"tool_name", act.tool_name}, {"tool_args", act.tool_args}}, false, now_ms});
            out.executed = true;
            out.summary = "waiting_approval: " + act.tool_name;
            return out;
        }

        const auto summary = atomic.succeeded ? atomic.observation.outcome_summary
            : (atomic.observation.error_kind.empty() ? atomic.observation.outcome_summary
               : "ERROR: " + atomic.observation.outcome_summary);
        GoalStep step{0, goal.goal_id, goal.step_count + 1,
            atomic.blocked ? "TOOL_BLOCKED" : "TOOL", act.tool_name, act.tool_args,
            summary, atomic.succeeded, now_ms};
        if (atomic.succeeded && abort_sig->load(std::memory_order_acquire) && goal.metadata.contains("tool_in_flight"))
            goal.metadata["interrupted_write_step"] = step.step_index;
        if (!record_tool_result(goal, step)) {
            out.summary = "Gagal menyimpan hasil eksekusi tool";
            return out;
        }
        out.executed = true;
        out.summary = atomic.blocked ? "tool blocked: " + act.tool_name
            : "tool " + act.tool_name + (atomic.succeeded ? " ok" : " err");
        return out;
    }

    if (act.kind == WorkerActionKind::Decompose) {
        std::ostringstream obs;
        out.executed = store_.transaction([&] {
            // Percabangan tugas -> otomatis mengkategorikan goal induk menjadi Hard!
            estimator_.escalate_on_branch(goal, static_cast<int>(act.subgoals.size()));
            goal.step_count   += 1;
            goal.status        = GoalStatus::WaitingChildren;
            goal.updated_at_ms = now_ms;
            if (!store_.update_goal(goal)) return false;

            obs << "Bercabang menjadi " << act.subgoals.size() << " sub-goal:";
            for (const auto& sg_title : act.subgoals) {
                const auto sg_est = estimator_.estimate_initial(sg_title, "", goal.topic_id);
                GoalTask sub;
                sub.parent_goal_id = goal.goal_id;
                sub.title          = sg_title;
                sub.topic_id       = goal.topic_id;
                sub.workspace_root = goal.workspace_root;
                sub.assigned_agent = goal.assigned_agent;
                sub.required_capability = goal.required_capability;
                sub.source         = GoalSource::SubGoal;
                sub.status         = GoalStatus::Open;
                // Anti-kudeta prioritas: sub-goal tidak melebihi importance induknya
                sub.importance     = goal.importance;
                sub.ease           = sg_est.ease;
                sub.difficulty     = sg_est.difficulty;
                sub.max_steps      = std::max(4, goal.max_steps - 2);
                sub.created_at_ms  = now_ms;
                sub.updated_at_ms  = now_ms;
                const int64_t sg_id = store_.create_goal(sub);

                if (!sg_id) return false;
                TaskHandoff handoff;
                handoff.goal_id = sg_id;
                handoff.from_agent = goal.assigned_agent;
                handoff.objective = sg_title;
                handoff.success_criteria = goal.success_criteria;
                handoff.created_at_ms = handoff.updated_at_ms = now_ms;
                handoff.to_capability = sub.required_capability;
                if (!store_.create_handoff(handoff)) return false;
                obs << " #" << sg_id << "(" << difficulty_class_name(sg_est.difficulty) << ")";
                AgendaIntention sub_int;
                sub_int.session_id     = it.session_id;
                sub_int.kind           = IntentionKind::AdvanceGoal;
                sub_int.linked_goal_id = sg_id;
                sub_int.cue_text       = sg_title;
                sub_int.urgency        = it.urgency;
                sub_int.ease_snapshot  = sg_est.ease;
                sub_int.status         = IntentionStatus::Active;
                sub_int.created_at_ms  = now_ms;
                sub_int.updated_at_ms  = now_ms;
                if (!store_.create_intention(sub_int)) return false;
            }

            GoalStep step{0, goal.goal_id, goal.step_count, "DECOMPOSE", "", "", obs.str(), true, now_ms};
            if (!store_.append_step(step)) return false;

            it.ease_snapshot = goal.ease;
            it.status = IntentionStatus::Active;
            it.updated_at_ms = now_ms;
            return store_.update_intention(it);
        });
        out.summary = out.executed ? obs.str() : "Gagal menyimpan dekomposisi";
        return out;
    }

    if (act.kind == WorkerActionKind::Sleep) {
        const int64_t sleep_ms = static_cast<int64_t>(act.sleep_sec) * 1000;
        it.status              = IntentionStatus::Deferred;
        it.defer_started_at_ms = now_ms;
        it.defer_until_ms      = now_ms + sleep_ms;
        it.max_defer_ms        = std::max(sleep_ms, traits.default_task_max_defer_ms);
        it.defer_count        += 1;
        it.decision_reason     = act.text;
        it.updated_at_ms       = now_ms;
        (void)store_.update_intention(it);

        out.executed = true;
        out.summary  = "sleep " + std::to_string(act.sleep_sec) + "s";
        return out;
    }

    if (act.kind == WorkerActionKind::AskUser) {
        suspend_goal_for_user(store_, goal, it, act.text, now_ms);
        emit_outbox({0, it.session_id, "ask_user", goal.goal_id, act.text, {}, false, now_ms});
        out.executed = true;
        out.summary  = "ask_user";
        return out;
    }

    // Complete atau Fail
    const bool achieved = (act.kind == WorkerActionKind::Complete);
    goal.status         = achieved ? GoalStatus::Achieved : GoalStatus::Failed;
    goal.result_summary = act.text;
    goal.step_count    += 1;
    goal.updated_at_ms  = now_ms;
    GoalStep step{0, goal.goal_id, goal.step_count, achieved ? "COMPLETE" : "FAIL", "", "",
                  act.text, achieved, now_ms};
    if (!on_goal_terminal_locked(goal, it, now_ms, &step)) {
        out.summary = "Gagal menyimpan status terminal";
        return out;
    }
    (void)estimator_.record_outcome(goal, std::max<int64_t>(0, now_ms - goal.created_at_ms));
    emit_outbox({0, it.session_id, "goal_update", goal.goal_id,
                 "Goal #" + std::to_string(goal.goal_id) + (achieved ? " selesai: " : " gagal: ") + act.text,
                 {{"status", achieved ? "achieved" : "failed"}}, false, now_ms});

    out.executed = true;
    out.summary  = achieved ? "goal achieved" : "goal failed";
    return out;
}

StepOutcome CognitiveCore::execute_reflection_maintenance(AgendaIntention& it, int64_t now_ms) {
    StepOutcome out;
    out.intention_id = it.intention_id;
    out.goal_id = it.linked_goal_id;
    const auto episode_id = it.payload.value("episode_id", std::string{});
    const auto goal = store_.get_goal(it.linked_goal_id);
    if (!goal || episode_id.empty()) {
        it.status = IntentionStatus::Dropped;
        it.updated_at_ms = now_ms;
        (void)store_.update_intention(it);
        out.executed = true;
        out.summary = "reflection skipped: goal or episode is missing";
        return out;
    }

    const auto steps = store_.list_steps(goal->goal_id, 20);
    const auto observations = store_.list_observations(goal->goal_id, 20);
    const auto episode = ExperienceProcessor::build_execution_episode(*goal, steps, observations, now_ms);
    std::vector<TaskExperience> prior;
    if (it.payload.contains("prior_experiences") && it.payload["prior_experiences"].is_array()) {
        for (const auto& row : it.payload["prior_experiences"]) {
            if (!row.is_object()) continue;
            TaskExperience experience;
            experience.exp_id = row.value("exp_id", int64_t{0});
            experience.goal_title = row.value("goal_title", std::string{});
            experience.topic_id = row.value("topic_id", std::string{});
            experience.steps_taken = row.value("steps_taken", 0);
            experience.branch_count = row.value("branch_count", 0);
            experience.succeeded = row.value("succeeded", false);
            experience.duration_ms = row.value("duration_ms", int64_t{0});
            experience.summary = row.value("summary", std::string{});
            experience.created_at_ms = row.value("created_at_ms", int64_t{0});
            prior.push_back(std::move(experience));
        }
    } else {
        prior = store_.find_similar_experiences(goal->title, goal->topic_id, 5);
    }
    const auto lessons = ExperienceProcessor::reflect_deterministic(episode, prior, episode_id);
    std::size_t persisted = 0;
    if (persist_reflected_lesson_fn_) {
        for (const auto& lesson : lessons) {
            try {
                const auto memory_id = persist_reflected_lesson_fn_(lesson);
                if (!memory_id.empty()) {
                    ++persisted;
                    notify_memory_event(memory_id, "MemoryAdded", lesson.topic_id);
                }
            } catch (const std::exception& error) {
                emit_log("experience reflection persistence failed", error.what());
            }
        }
    }

    it.status = IntentionStatus::Fulfilled;
    it.updated_at_ms = now_ms;
    (void)store_.update_intention(it);
    out.executed = true;
    out.summary = "experience reflection completed; lessons=" + std::to_string(lessons.size()) +
                  ", persisted=" + std::to_string(persisted);
    return out;
}

StepOutcome CognitiveCore::step_once(int64_t now_ms) {
    std::lock_guard<std::mutex> lock(exec_mtx_);
    StepOutcome out;
    if (!open_) return out;

    const int64_t now = now_ms > 0 ? now_ms : now_epoch_ms();

    // 1. Sinkronkan GoalTask runnable yang belum punya AgendaIntention(AdvanceGoal)
    const auto active_goals = store_.list_goals(false);
    auto active_ints        = store_.list_intentions(true);

    std::unordered_map<int64_t, GoalTask> goals_by_id;
    std::unordered_set<int64_t> goals_with_intention;
    for (const auto& g : active_goals) goals_by_id[g.goal_id] = g;
    for (const auto& it : active_ints) {
        if ((it.kind == IntentionKind::AdvanceGoal || it.kind == IntentionKind::Curiosity) &&
            it.linked_goal_id > 0) {
            goals_with_intention.insert(it.linked_goal_id);
        }
    }
    for (const auto& g : active_goals) {
        if ((g.status == GoalStatus::Open || g.status == GoalStatus::InProgress) &&
            !goals_with_intention.count(g.goal_id)) {
            AgendaIntention ni;
            ni.kind           = g.metadata.value("curiosity", false)
                                    ? IntentionKind::Curiosity : IntentionKind::AdvanceGoal;
            ni.linked_goal_id = g.goal_id;
            ni.cue_text       = g.title;
            ni.urgency        = std::clamp(g.importance, 0.25f, 0.85f);
            ni.ease_snapshot  = g.ease;
            ni.status         = IntentionStatus::Active;
            ni.created_at_ms  = now;
            ni.updated_at_ms  = now;
            ni.intention_id   = store_.create_intention(ni);
            if (ni.intention_id > 0) active_ints.push_back(std::move(ni));
        }
    }

    const auto traits = get_traits();
    std::string affect_session = cfg_.default_session_id.empty() ? "default" : cfg_.default_session_id;
    for (const auto& intention : active_ints) {
        if (!intention.session_id.empty()) { affect_session = intention.session_id; break; }
    }
    const auto affect = get_affect(affect_session);
    const auto sel    = policy_.select_next_intention(active_ints, goals_by_id, traits, affect, now);
    out.next_wake_ms  = sel.earliest_wake_ms;

    if (!sel.has_selection) {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now, "idle");
        return out;
    }

    auto opt_it = store_.get_intention(sel.intention_id);
    if (!opt_it) return out;
    AgendaIntention it = *opt_it;

    auto abort_sig = std::make_shared<std::atomic<bool>>(false);
    {
        std::lock_guard<std::mutex> alk(abort_mtx_);
        if (foreground_active_.load(std::memory_order_acquire)) {
            out.preempted = true;
            return out;
        }
        active_abort_ = abort_sig;
    }
    struct AbortReset {
        std::mutex& m;
        std::shared_ptr<std::atomic<bool>>& ptr;
        ~AbortReset() {
            std::lock_guard<std::mutex> lk(m);
            ptr.reset();
        }
    } reset_guard{abort_mtx_, active_abort_};

    if (it.kind == IntentionKind::ReplyUser) {
        {
            std::lock_guard<std::mutex> slk(snap_mtx_);
            refresh_snapshot_locked(now, "menyiapkan balasan tertunda", nullptr, sel.reason);
        }
        out = execute_deferred_reply(it, sel.forced_by_timeout, now, abort_sig);
    } else if (it.kind == IntentionKind::AdvanceGoal || it.kind == IntentionKind::Curiosity) {
        auto git = goals_by_id.find(it.linked_goal_id);
        if (git != goals_by_id.end()) {
            GoalTask g = git->second;
            {
                std::lock_guard<std::mutex> slk(snap_mtx_);
                refresh_snapshot_locked(now, "", &g, sel.reason);
            }
            out = execute_goal_step(it, g, traits, now, abort_sig);
        }
    } else if (it.kind == IntentionKind::MaintainMemory) {
        {
            std::lock_guard<std::mutex> slk(snap_mtx_);
            refresh_snapshot_locked(now, "konsolidasi memori", nullptr, sel.reason);
        }
        if (it.payload.value("maintenance_kind", std::string{}) == "reflect_experience") {
            if (abort_sig->load(std::memory_order_acquire)) {
                out.preempted = true;
            } else {
                out = execute_reflection_maintenance(it, now);
            }
        } else {
            if (maintenance_fn_) maintenance_fn_(abort_sig);
            if (!abort_sig->load(std::memory_order_relaxed)) {
                it.status        = IntentionStatus::Fulfilled;
                it.updated_at_ms = now;
                (void)store_.update_intention(it);
                out.executed = true;
                out.summary  = "maintenance completed";
            } else {
                out.preempted = true;
            }
        }
    }

    {
        std::lock_guard<std::mutex> slk(snap_mtx_);
        refresh_snapshot_locked(now_epoch_ms());
    }
    out.next_wake_ms = sel.earliest_wake_ms;
    return out;
}

void CognitiveCore::worker_loop() {
    while (!stop_requested_.load(std::memory_order_acquire)) {
        if (foreground_active_.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lk(wake_mtx_);
            wake_cv_.wait_for(lk, std::chrono::milliseconds(150), [this]() {
                return stop_requested_.load(std::memory_order_acquire) ||
                       !foreground_active_.load(std::memory_order_acquire);
            });
            continue;
        }

        uint64_t observed;
        {
            std::lock_guard<std::mutex> lock(wake_mtx_);
            observed = wake_generation_;
        }
        auto changed = [&] { return stop_requested_.load(std::memory_order_acquire) || wake_generation_ != observed; };
        const int64_t now = now_epoch_ms();
        const auto res    = step_once(now);
        if (stop_requested_.load(std::memory_order_acquire)) break;

        if (res.executed && !res.preempted) {
            // Jeda sangat singkat antar langkah agar foreground selalu responsif
            std::unique_lock<std::mutex> lk(wake_mtx_);
            wake_cv_.wait_for(lk, std::chrono::milliseconds(80), changed);
            continue;
        }

        // Tidur efisien hingga earliest_wake_ms (atau interval idle default)
        int64_t wait_ms = cfg_.idle_poll_interval_ms;
        if (res.next_wake_ms > now) {
            wait_ms = std::min(wait_ms, std::max<int64_t>(50, res.next_wake_ms - now));
        }

        std::unique_lock<std::mutex> lk(wake_mtx_);
        wake_cv_.wait_for(lk, std::chrono::milliseconds(wait_ms), changed);
    }
}

} // namespace simulacrum::cognitive
