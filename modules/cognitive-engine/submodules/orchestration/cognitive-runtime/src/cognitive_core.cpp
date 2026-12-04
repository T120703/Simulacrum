#include "cognitive/runtime/cognitive_core.hpp"

#include <algorithm>
#include <chrono>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace simulacrum::cognitive {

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
    if (!store_.open(cfg_.db_path, error_out, log_sink_)) return false;

    if (cfg_.register_builtin_tools) {
        tools_.register_builtin_workspace_tools();
    }

    estimator_.configure(&store_, std::move(memory_provider), log_sink_);
    policy_.set_log_sink(log_sink_);

    open_ = true;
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
        if (it.kind == IntentionKind::ReplyUser &&
            it.status == IntentionStatus::Deferred &&
            it.linked_goal_id == goal_id) {
            it.defer_until_ms = now_ms;
            it.urgency        = std::min(1.0f, it.urgency + 0.35f);
            it.updated_at_ms  = now_ms;
            (void)store_.update_intention(it);
        }
    }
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
            if (!store_.select_work(sid, reply.linked_goal_id)) return false;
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
    return store_.update_intention(*it);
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
    const std::string root  = !g->workspace_root.empty() ? g->workspace_root : cfg_.default_workspace_root;

    auto profile = g->assigned_agent.empty() ? std::optional<AgentProfile>(agents_.find_for_capability(g->required_capability))
                                             : agents_.find_by_id(g->assigned_agent);
    if (!profile || !agents_.is_tool_allowed(*profile, tname)) {
        message_out = "Tool tidak diizinkan untuk agen ini";
        return false;
    }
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
    if (!reserve_tool_write(*g, tname)) {
        message_out = "Gagal menyimpan awal eksekusi tool.";
        return false;
    }
    const auto tres = tools_.execute(tname, targs, root, cfg_.tool_policy);
    const int64_t now = now_epoch_ms();

    GoalStep step;
    step.goal_id             = g->goal_id;
    step.step_index          = g->step_count + 1;
    step.action_kind         = "TOOL";
    step.tool_name           = tname;
    step.tool_args           = targs;
    step.observation_summary = tres.ok ? tres.output : ("ERROR: " + tres.error);
    step.succeeded           = tres.ok;
    step.created_at_ms       = now;
    if (!record_tool_result(*g, step)) {
        message_out = "Gagal menyimpan hasil eksekusi tool.";
        return false;
    }

    message_out = "Diizinkan & dijalankan (" + tname + "): " + (tres.ok ? "OK" : tres.error);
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
        if (it.linked_goal_id == goal_id && it.kind == IntentionKind::AdvanceGoal) {
            it.status        = IntentionStatus::Dropped;
            it.updated_at_ms = now;
            (void)store_.update_intention(it);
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
            if (it.linked_goal_id != parent->goal_id || it.kind != IntentionKind::AdvanceGoal) continue;
            it.status = IntentionStatus::Active;
            it.updated_at_ms = it.defer_until_ms = now;
            if (!store_.update_intention(it)) return false;
        }
        return true;
    });
    if (saved) {
        for (const auto& item : notifications) emit_outbox(item);
    }
    return saved;
}

StepOutcome CognitiveCore::execute_goal_step(AgendaIntention& it,
                                             GoalTask& goal,
                                             const CognitiveTraits& traits,
                                             int64_t now_ms,
                                             const std::shared_ptr<std::atomic<bool>>& abort_sig) {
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
        if (!agents_.is_tool_allowed(*profile, act.tool_name)) {
            out.summary = "Tool ditolak untuk " + profile->agent_id + ": " + act.tool_name;
            store_.append_step({0, goal.goal_id, ++goal.step_count, "TOOL", act.tool_name, act.tool_args,
                                out.summary, false, now_ms});
            goal.updated_at_ms = now_ms;
            store_.update_goal(goal);
            out.executed = true;
            return out;
        }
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

        if (tools_.requires_approval(act.tool_name, cfg_.tool_policy)) {
            goal.status = GoalStatus::WaitingApproval;
            goal.metadata["pending_approval"] = {
                {"tool_name", act.tool_name},
                {"tool_args", act.tool_args}
            };
            goal.updated_at_ms = now_ms;
            (void)store_.update_goal(goal);

            emit_outbox({0, it.session_id, "approval_request", goal.goal_id,
                         "Goal #" + std::to_string(goal.goal_id) + " meminta izin menjalankan " +
                         act.tool_name + " (" + act.tool_args + "). Gunakan /approve " +
                         std::to_string(goal.goal_id),
                         {{"tool_name", act.tool_name}, {"tool_args", act.tool_args}}, false, now_ms});
            out.executed = true;
            out.summary  = "waiting_approval: " + act.tool_name;
            return out;
        }

        const std::string root = !goal.workspace_root.empty() ? goal.workspace_root : cfg_.default_workspace_root;
        if (!reserve_tool_write(goal, act.tool_name)) {
            out.summary = "Gagal menyimpan awal eksekusi tool";
            return out;
        }
        const auto tres = tools_.execute(act.tool_name, act.tool_args, root, cfg_.tool_policy);

        GoalStep step;
        step.goal_id             = goal.goal_id;
        step.step_index          = goal.step_count + 1;
        step.action_kind         = "TOOL";
        step.tool_name           = act.tool_name;
        step.tool_args           = act.tool_args;
        step.observation_summary = tres.ok ? tres.output : ("ERROR: " + tres.error);
        step.succeeded           = tres.ok;
        step.created_at_ms       = now_ms;
        if (tres.ok && abort_sig->load(std::memory_order_acquire) && goal.metadata.contains("tool_in_flight"))
            goal.metadata["interrupted_write_step"] = step.step_index;
        if (!record_tool_result(goal, step)) {
            out.summary = "Gagal menyimpan hasil eksekusi tool";
            return out;
        }

        out.executed = true;
        out.summary  = "tool " + act.tool_name + (tres.ok ? " ok" : " err");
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
        goal.status        = GoalStatus::Blocked;
        goal.updated_at_ms = now_ms;
        (void)store_.update_goal(goal);

        GoalStep step{0, goal.goal_id, goal.step_count + 1, "ASK_USER", "", "", act.text, true, now_ms};
        (void)store_.append_step(step);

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
        if (it.kind == IntentionKind::AdvanceGoal && it.linked_goal_id > 0) {
            goals_with_intention.insert(it.linked_goal_id);
        }
    }
    for (const auto& g : active_goals) {
        if ((g.status == GoalStatus::Open || g.status == GoalStatus::InProgress) &&
            !goals_with_intention.count(g.goal_id)) {
            AgendaIntention ni;
            ni.kind           = IntentionKind::AdvanceGoal;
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
    const auto affect = get_affect("default");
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
    } else if (it.kind == IntentionKind::AdvanceGoal) {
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
