#include "persona/persona_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::persona {

namespace {

int64_t now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string get_ctx(const std::unordered_map<std::string, std::string>& ctx, const std::string& key) {
    auto it = ctx.find(key);
    return (it != ctx.end()) ? it->second : std::string();
}

int get_ctx_int(const std::unordered_map<std::string, std::string>& ctx, const std::string& key, int def_val) {
    auto it = ctx.find(key);
    if (it == ctx.end() || it->second.empty()) return def_val;
    try { return std::stoi(it->second); } catch (...) { return def_val; }
}

} // namespace

PersonaEngine::~PersonaEngine() {
    close();
}

std::string PersonaEngine::norm_session_id(const std::string& sid) {
    return sid.empty() ? std::string("default") : sid;
}

EmotionModel::Ptr PersonaEngine::make_builtin_model(const std::string& model_id) {
    const std::string low = ascii_lower(model_id);
    if (low == "none" || low == "null") {
        return std::make_shared<NullEmotionModel>();
    }
    return std::make_shared<PlutchikEmotionModel>();
}

void PersonaEngine::emit_log(const std::string& tag,
                             const std::string& summary,
                             const std::string& detail) const {
    if (log_sink_) log_sink_(tag, summary, detail);
}

PersonaEngine::SessionRuntime& PersonaEngine::ensure_session_locked(const std::string& sid) {
    auto& sr = sessions_[sid];
    if (!sr.loaded) {
        sr.emotion_state   = store_.load_emotion_state(*emotion_model_, policy_, sid);
        sr.prev_turn_at_ms = sr.emotion_state.last_updated_at_ms;
        sr.loaded          = true;
    }
    return sr;
}

EmotionState PersonaEngine::current_emotion_locked(const std::string& sid) const {
    auto it = sessions_.find(sid);
    if (it != sessions_.end() && it->second.loaded) {
        return it->second.emotion_state;
    }
    return store_.load_emotion_state(*emotion_model_, policy_, sid);
}

PersonaResult<bool> PersonaEngine::open(const PersonaConfig& cfg,
                                        EmbeddingAdapter::Ptr embedder,
                                        PersonaLogSink log_sink,
                                        EmotionModel::Ptr emotion_model) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (open_) {
        for (const auto& [sid, sr] : sessions_) {
            if (sr.loaded) (void)store_.save_emotion_state(sr.emotion_state, sid);
        }
        sessions_.clear();
        store_.close();
        open_ = false;
    }

    if (cfg.db_path.empty()) {
        return PersonaResult<bool>::fail(PersonaStatus::ErrorInvalidConfig, "PersonaConfig::db_path kosong");
    }

    cfg_      = cfg;
    embedder_ = std::move(embedder);
    log_sink_ = std::move(log_sink);

    std::string db_err;
    if (!store_.open(cfg_.db_path, db_err, log_sink_)) {
        return PersonaResult<bool>::fail(PersonaStatus::ErrorDatabaseIo, db_err);
    }
    (void)store_.ensure_default_profile();
    profile_ = store_.load_profile();

    const std::string effective_model_id =
        !cfg_.emotion_model_id.empty() ? cfg_.emotion_model_id : profile_.emotion_model_id;
    emotion_model_ = emotion_model ? std::move(emotion_model) : make_builtin_model(effective_model_id);
    policy_        = profile_.to_emotion_policy(cfg_.idle_decay_sec);

    if (embedder_ && embedder_->ready()) {
        (void)store_.backfill_embeddings(embedder_.get());
    }

    matcher_.configure(&store_, embedder_, cfg_.proto_cache_path, log_sink_);
    (void)matcher_.reload();

    FeedbackAnalyzerConfig facfg;
    facfg.idle_decay_sec          = cfg_.idle_decay_sec;
    facfg.quick_reply_max_sec     = cfg_.quick_reply_max_sec;
    facfg.default_window_messages = std::max<size_t>(1, cfg_.default_history_window);
    feedback_analyzer_.configure(facfg, &store_, &matcher_, log_sink_);

    greeting_mgr_.set_idle_gap_sec(cfg_.idle_decay_sec);

    open_ = true;
    auto& def_sess = ensure_session_locked("default");

    const auto st = store_.stats();
    emit_log("PERSONA",
             "PersonaEngine ready: " + cfg_.db_path +
             " model=" + emotion_model_->model_id() +
             " matcher=" + (matcher_.using_embeddings() ? "embedding" : "lexical") +
             " triggers=" + std::to_string(st.total_triggers) +
             " exemplars=" + std::to_string(st.seed_exemplars + st.evolved_exemplars) +
             " emotion=" + emotion_model_->display_label(def_sess.emotion_state));

    return PersonaResult<bool>::success(true);
}

void PersonaEngine::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) return;
    for (const auto& [sid, sr] : sessions_) {
        if (sr.loaded) (void)store_.save_emotion_state(sr.emotion_state, sid);
    }
    sessions_.clear();
    store_.close();
    open_ = false;
}

bool PersonaEngine::is_open() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return open_;
}

void PersonaEngine::set_emotion_model(EmotionModel::Ptr model) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!model) return;
    emotion_model_ = std::move(model);
    if (open_) {
        for (auto& [sid, sr] : sessions_) {
            if (sr.emotion_state.model_id != emotion_model_->model_id()) {
                sr.emotion_state = emotion_model_->make_baseline(policy_, sr.prev_turn_at_ms);
            }
        }
    }
}

EmotionModel::Ptr PersonaEngine::emotion_model() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return emotion_model_;
}

void PersonaEngine::seed_history(const std::string& last_stimulus_text,
                                 const std::string& last_response_text,
                                 int64_t last_event_ms,
                                 const std::string& session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) return;
    auto& sr = ensure_session_locked(norm_session_id(session_id));
    sr.prev_user_text      = last_stimulus_text;
    sr.prev_assistant_text = last_response_text;
    if (last_event_ms > 0) sr.prev_turn_at_ms = last_event_ms;
}

bool PersonaEngine::apply_closed_loop_locked(const std::string& sid,
                                             float satisfaction_score,
                                             const std::vector<std::string>& explicit_ids,
                                             float& delta_w_out,
                                             size_t& pruned_out,
                                             std::vector<std::string>& affected_ids_out) {
    delta_w_out = 0.0f;
    pruned_out  = 0;
    affected_ids_out.clear();

    const float sat  = std::clamp(satisfaction_score, 0.0f, 1.0f);
    const float base = cfg_.closed_loop_reward_baseline;

    int64_t staged_id   = 0;
    int64_t staged_turn = 0;

    if (!explicit_ids.empty()) {
        affected_ids_out = explicit_ids;
    } else {
        auto staged = store_.peek_latest_staging(sid);
        if (!staged) return false;
        staged_id        = staged->staging_id;
        staged_turn      = staged->turn_id;
        affected_ids_out = staged->used_exemplar_ids;
    }

    if (sat >= base + 0.10f) {
        delta_w_out = (sat - base) * 0.20f;
    } else if (sat <= base - 0.20f) {
        delta_w_out = (sat - base) * 0.25f;
    }

    for (const auto& ex_id : affected_ids_out) {
        (void)store_.adjust_exemplar_weight(ex_id, delta_w_out, sat);
    }
    if (delta_w_out < 0.0f) {
        pruned_out = store_.prune_weak_evolved(cfg_.evolved_prune_min_weight);
    }
    if (staged_id > 0) {
        (void)store_.clear_staging(staged_id);
    }

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "closed_loop sid=" << sid
        << " turn=" << staged_turn
        << " s_delayed=" << std::fixed << std::setprecision(2) << sat
        << " delta_w=" << std::showpos << delta_w_out << std::noshowpos
        << " updated=" << affected_ids_out.size()
        << " pruned=" << pruned_out;
    emit_log("PERSONA", oss.str());
    return true;
}

PersonaResult<AppraisalResult> PersonaEngine::appraise(const PersonaStimulus& stimulus) {
    PostFeedbackHook post_fb_hook;
    std::vector<std::string> fb_affected_ids;
    float fb_score = 0.0f;
    size_t fb_pruned = 0;
    bool ran_closed_loop = false;
    std::string sid;
    AppraisalResult out;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_) {
            return PersonaResult<AppraisalResult>::fail(PersonaStatus::ErrorNotOpen, "PersonaEngine belum dibuka");
        }

        sid = norm_session_id(stimulus.session_id);
        const int64_t now = stimulus.now_ms > 0 ? stimulus.now_ms : now_epoch_ms();
        auto& sr = ensure_session_locked(sid);

        const EmotionState base_state =
            stimulus.state_override.has_value() ? *stimulus.state_override : sr.emotion_state;
        const std::string topic_label   = get_ctx(stimulus.context, "topic");
        const int         override_hour = get_ctx_int(stimulus.context, "override_hour", -1);

        out.session_id    = sid;
        out.stimulus_kind = stimulus.kind;
        out.greeting      = greeting_mgr_.build_context(
            static_cast<size_t>(std::max<int64_t>(0, base_state.turn_counter)),
            sr.prev_turn_at_ms, now, topic_label, override_hour);

        EmotionStepInput em_in;
        em_in.now_ms = now;

        if (stimulus.kind == StimulusKind::SystemEvent) {
            const std::string ev_name = stimulus.event_name.empty() ? "system_event" : stimulus.event_name;
            out.resolved_intent_tag = ev_name;

            if (ev_name == "startup_greeting") {
                auto plan = greeting_mgr_.build_startup_plan(&store_, out.greeting, now);
                em_in = plan.emotion_input;
                out.startup_plan = std::move(plan);
            } else {
                const std::string cflag = !get_ctx(stimulus.context, "context_flag").empty()
                                              ? get_ctx(stimulus.context, "context_flag")
                                              : out.greeting.arrival_flag;
                if (auto rule = store_.find_best_trigger("system_event", ev_name, cflag)) {
                    em_in.intent.active            = true;
                    em_in.intent.source_tag        = rule->tag;
                    em_in.intent.target_tag        = rule->target_emotion;
                    em_in.intent.target_intensity  = rule->target_intensity;
                    em_in.intent.target_dimensions = rule->merged_dimensions();
                    em_in.intent.block_opposite    = rule->block_opposite;
                    em_in.intent.is_friction       =
                        ExternalFeedbackAnalyzer::is_friction_tag(rule->tag, rule->satisfaction_delta);
                }
                em_in.force_idle_decay = (out.greeting.arrival == ArrivalStatus::ReturningAfterGap);
            }

            if (stimulus.explicit_satisfaction.has_value() &&
                stimulus.evaluate_pending_feedback && stimulus.persist_state) {
                ran_closed_loop = apply_closed_loop_locked(
                    sid, *stimulus.explicit_satisfaction, {},
                    out.closed_loop_delta_w, fb_pruned, fb_affected_ids);
                out.closed_loop_applied = ran_closed_loop;
                out.closed_loop_pruned  = fb_pruned;
                fb_score                = *stimulus.explicit_satisfaction;
            }
        } else {
            FeedbackAnalysisInput fin;
            fin.messages                 = stimulus.messages;
            fin.max_window_messages      = stimulus.max_window_messages;
            fin.prev_user_text           = sr.prev_user_text;
            fin.prev_user_embedding      = sr.prev_user_embedding;
            fin.prev_assistant_text      = sr.prev_assistant_text;
            fin.prev_assistant_embedding = sr.prev_assistant_embedding;
            fin.prev_turn_at_ms          = sr.prev_turn_at_ms;
            fin.now_ms                   = now;
            fin.context_flag             = !get_ctx(stimulus.context, "context_flag").empty()
                                               ? get_ctx(stimulus.context, "context_flag")
                                               : out.greeting.arrival_flag;
            fin.explicit_satisfaction    = stimulus.explicit_satisfaction;

            EmbeddingAdapter* active_emb = (embedder_ && embedder_->ready()) ? embedder_.get() : nullptr;
            out.feedback                 = feedback_analyzer_.analyze(fin, active_emb);
            out.resolved_intent_tag      = out.feedback.resolved_intent_tag;
            em_in                        = out.feedback.emotion_input;

            if (stimulus.evaluate_pending_feedback && stimulus.persist_state &&
                out.feedback.has_delayed_feedback) {
                ran_closed_loop = apply_closed_loop_locked(
                    sid, out.feedback.s_delayed, {},
                    out.closed_loop_delta_w, fb_pruned, fb_affected_ids);
                out.closed_loop_applied = ran_closed_loop;
                out.closed_loop_pruned  = fb_pruned;
                fb_score                = out.feedback.s_delayed;
            }
        }

        if (pre_emotion_hook_) {
            pre_emotion_hook_(stimulus, out.feedback, em_in);
        }

        out.emotion_transition = emotion_model_->step(base_state, em_in, policy_);
        if (out.emotion_transition.display_label.empty()) {
            out.emotion_transition.display_label =
                emotion_model_->display_label(out.emotion_transition.current);
        }

        emit_log("EMOTION", out.emotion_transition.reason);

        if (stimulus.persist_state) {
            sr.emotion_state = out.emotion_transition.current;
            (void)store_.save_emotion_state(sr.emotion_state, sid);
        }

        post_fb_hook = post_feedback_hook_;
    }

    if (ran_closed_loop && post_fb_hook) {
        post_fb_hook(sid, fb_score, fb_affected_ids, fb_pruned);
    }
    return PersonaResult<AppraisalResult>::success(std::move(out));
}

PersonaResult<PersonaGuidance> PersonaEngine::select_guidance(const GuidanceQuery& query) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) {
        return PersonaResult<PersonaGuidance>::fail(PersonaStatus::ErrorNotOpen, "PersonaEngine belum dibuka");
    }

    const std::string sid = norm_session_id(query.session_id);
    auto& sr              = ensure_session_locked(sid);
    const EmotionState st = query.emotion_override.has_value() ? *query.emotion_override : sr.emotion_state;

    ExemplarQuery eq;
    eq.intent_tag   = query.intent_tag.empty() ? "casual" : query.intent_tag;
    eq.emotion_tag  = st.primary_tag;
    eq.intensity    = st.intensity;
    eq.blocked_tags = query.blocked_tags;
    eq.cue_input    = query.cue_text;
    eq.current_turn = st.turn_counter;
    eq.max_count    = query.max_exemplars > 0
                          ? query.max_exemplars
                          : static_cast<size_t>(std::max(1, profile_.max_exemplars));
    eq.rng_seed     = query.rng_seed;

    EmbeddingAdapter* active_emb = (embedder_ && embedder_->ready()) ? embedder_.get() : nullptr;

    PersonaGuidance g;
    g.profile       = profile_;
    g.emotion_state = st;
    g.display_label = emotion_model_->display_label(st);
    g.tags          = query.tags;
    g.header_notes  = query.header_notes;

    // Sisipkan catatan sapaan pembuka sebelumnya (jika ada dan bukan startup lagi)
    if (!sr.pending_proactive_note.empty() && eq.intent_tag != "startup_greeting") {
        g.header_notes.insert(g.header_notes.begin(), sr.pending_proactive_note);
    }

    g.exemplars = store_.select_exemplars(eq, emotion_model_.get(), active_emb);
    g.used_exemplar_ids.reserve(g.exemplars.size());
    for (const auto& ex : g.exemplars) g.used_exemplar_ids.push_back(ex.exemplar.id);

    if (guidance_filter_hook_) {
        guidance_filter_hook_(query, g);
    }

    if (query.mark_used && !g.used_exemplar_ids.empty()) {
        (void)store_.mark_exemplars_used(g.used_exemplar_ids, st.turn_counter);
    }

    return PersonaResult<PersonaGuidance>::success(std::move(g));
}

PersonaResult<bool> PersonaEngine::record_response(const ResponseRecord& record) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) {
        return PersonaResult<bool>::fail(PersonaStatus::ErrorNotOpen, "PersonaEngine belum dibuka");
    }

    const std::string sid = norm_session_id(record.session_id);
    const int64_t now     = record.now_ms > 0 ? record.now_ms : now_epoch_ms();
    auto& sr              = ensure_session_locked(sid);

    if (record.remember_as_proactive_note) {
        sr.pending_proactive_note = GreetingManager::render_previous_startup_note(record.response_text);
    } else {
        sr.pending_proactive_note.clear();
    }

    if (!record.stage_for_feedback) {
        return PersonaResult<bool>::success(true);
    }

    std::vector<float> u_emb, a_emb;
    if (embedder_ && embedder_->ready()) {
        if (!record.stimulus_text.empty()) u_emb = embedder_->embed(record.stimulus_text);
        if (!record.response_text.empty()) a_emb = embedder_->embed(record.response_text);
    }

    sr.prev_user_text           = record.stimulus_text;
    sr.prev_assistant_text      = record.response_text;
    sr.prev_user_embedding      = std::move(u_emb);
    sr.prev_assistant_embedding = std::move(a_emb);
    sr.prev_turn_at_ms          = now;

    PersonaStagingEntry stage;
    stage.session_id        = sid;
    stage.turn_id           = sr.emotion_state.turn_counter;
    stage.intent_tag        = record.intent_tag.empty() ? "casual" : record.intent_tag;
    stage.emotion           = sr.emotion_state.primary_tag;
    stage.intensity         = sr.emotion_state.intensity;
    stage.cue_text          = record.stimulus_text;
    stage.reply_text        = record.response_text;
    stage.used_exemplar_ids = record.used_exemplar_ids;
    stage.s_instant         = record.s_instant;
    stage.created_at        = now;
    (void)store_.push_staging(stage);

    return PersonaResult<bool>::success(true);
}

PersonaResult<bool> PersonaEngine::apply_feedback(float satisfaction_score,
                                                  const std::vector<std::string>& exemplar_ids,
                                                  const std::string& session_id) {
    PostFeedbackHook hook;
    std::vector<std::string> affected;
    float delta_w = 0.0f;
    size_t pruned = 0;
    bool applied  = false;
    const std::string sid = norm_session_id(session_id);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_) {
            return PersonaResult<bool>::fail(PersonaStatus::ErrorNotOpen, "PersonaEngine belum dibuka");
        }
        applied = apply_closed_loop_locked(sid, satisfaction_score, exemplar_ids, delta_w, pruned, affected);
        hook    = post_feedback_hook_;
    }

    if (applied && hook) {
        hook(sid, std::clamp(satisfaction_score, 0.0f, 1.0f), affected, pruned);
    }
    return PersonaResult<bool>::success(applied);
}

PersonaSnapshot PersonaEngine::snapshot(const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    PersonaSnapshot snap;
    snap.session_id = norm_session_id(session_id);
    if (!open_) return snap;

    snap.profile          = profile_;
    snap.emotion_state    = current_emotion_locked(snap.session_id);
    snap.display_label    = emotion_model_ ? emotion_model_->display_label(snap.emotion_state)
                                           : snap.emotion_state.primary_tag;
    snap.stats            = store_.stats();
    snap.using_embeddings = matcher_.using_embeddings();
    snap.db_path          = cfg_.db_path;
    return snap;
}

PersonaProfile PersonaEngine::profile() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return profile_;
}

EmotionState PersonaEngine::emotion_state(const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) return EmotionState{};
    return current_emotion_locked(norm_session_id(session_id));
}

PersonaResult<PersonaReloadReport> PersonaEngine::reload() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) {
        return PersonaResult<PersonaReloadReport>::fail(PersonaStatus::ErrorNotOpen, "PersonaEngine belum dibuka");
    }

    PersonaReloadReport rep;
    if (embedder_ && embedder_->ready()) {
        rep.backfilled_embeddings = store_.backfill_embeddings(embedder_.get());
    }
    (void)matcher_.reload();

    profile_ = store_.load_profile();
    policy_  = profile_.to_emotion_policy(cfg_.idle_decay_sec);

    rep.profile          = profile_;
    rep.stats            = store_.stats();
    rep.using_embeddings = matcher_.using_embeddings();

    emit_log("PERSONA",
             "reload ok: backfilled=" + std::to_string(rep.backfilled_embeddings) +
             " triggers=" + std::to_string(rep.stats.total_triggers) +
             " exemplars=" + std::to_string(rep.stats.seed_exemplars + rep.stats.evolved_exemplars));
    return PersonaResult<PersonaReloadReport>::success(std::move(rep));
}

PersonaResult<EmotionState> PersonaEngine::reset_emotion(int64_t now_ms, const std::string& session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) {
        return PersonaResult<EmotionState>::fail(PersonaStatus::ErrorNotOpen, "PersonaEngine belum dibuka");
    }

    const std::string sid = norm_session_id(session_id);
    const int64_t now     = now_ms > 0 ? now_ms : now_epoch_ms();
    auto& sr              = ensure_session_locked(sid);
    const int64_t turns   = sr.emotion_state.turn_counter;
    sr.emotion_state      = emotion_model_->make_baseline(policy_, now);
    sr.emotion_state.turn_counter = turns;
    (void)store_.save_emotion_state(sr.emotion_state, sid);

    return PersonaResult<EmotionState>::success(sr.emotion_state);
}

void PersonaEngine::set_pre_emotion_hook(PreEmotionHook hook) {
    std::lock_guard<std::mutex> lock(mutex_);
    pre_emotion_hook_ = std::move(hook);
}

void PersonaEngine::set_guidance_filter_hook(GuidanceFilterHook hook) {
    std::lock_guard<std::mutex> lock(mutex_);
    guidance_filter_hook_ = std::move(hook);
}

void PersonaEngine::set_post_feedback_hook(PostFeedbackHook hook) {
    std::lock_guard<std::mutex> lock(mutex_);
    post_feedback_hook_ = std::move(hook);
}

} // namespace simulacrum::persona