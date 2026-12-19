#include "intent-recognizer/intent_recognizer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

namespace {

void truncate_top_k(std::vector<IntentMatch>& matches, int k) {
    if (k <= 0 || matches.size() <= static_cast<size_t>(k)) return;
    std::vector<IntentMatch> filtered;
    filtered.reserve(static_cast<size_t>(k));
    for (const auto& m : matches) {
        if (m.accepted && filtered.size() < static_cast<size_t>(k)) filtered.push_back(m);
    }
    for (const auto& m : matches) {
        if (!m.accepted && filtered.size() < static_cast<size_t>(k)) filtered.push_back(m);
    }
    std::sort(filtered.begin(), filtered.end(),
              [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    matches = std::move(filtered);
}

ClauseIntentResult evaluate_unit_clause(
        const IntentDefinitionSet& defs,
        const StateEnricher& enricher,
        const std::unordered_map<std::string, size_t>& def_idx,
        const ClauseInfo& clause,
        size_t clause_pos,
        size_t order,
        const std::map<std::string, std::string>& effective_cues,
        const std::vector<ClauseAttentionLink>& attentions,
        const SystemState& base_state,
        const IntentClassifier::ClassificationOutput& cls,
        bool has_text_matches,
        int top_k) {
    ClauseIntentResult cr;
    cr.clause_index = clause.index;
    cr.order        = order;
    cr.raw_text     = clause.raw_text;
    cr.clean_text   = clause.clean_text;
    cr.is_question  = clause.is_question;
    cr.cues         = effective_cues;
    cr.attentions   = attentions;

    SystemState unit_state = base_state;
    for (const auto& [ck, cv] : effective_cues) {
        if (!unit_state.has(ck)) unit_state.set(ck, cv);
    }

    const size_t n = defs.intents.size();
    ActivationMap act;
    for (const auto& def : defs.intents) act.emplace(def.key, IntentActivation{});

    if (has_text_matches) {
        for (const auto& def : defs.intents) {
            if (!def.has_text()) continue;
            auto sit = cls.per_clause_scores.find(def.key);
            if (sit == cls.per_clause_scores.end() || clause_pos >= sit->second.size()) continue;
            const float cal_s = sit->second[clause_pos];
            float raw_s = cal_s;
            auto rit = cls.per_clause_raw_scores.find(def.key);
            if (rit != cls.per_clause_raw_scores.end() && clause_pos < rit->second.size()) {
                raw_s = rit->second[clause_pos];
            }
            IntentMatch m;
            m.key            = def.key;
            m.raw_score      = raw_s;
            m.base_score     = cal_s;
            m.score          = cal_s;
            m.threshold      = def.threshold;
            m.accepted       = (cal_s >= def.threshold);
            m.source         = IntentSource::Text;
            m.role           = def.role;
            m.matched_clause = static_cast<int>(clause.index);
            m.metadata       = def.metadata;
            cr.matches.push_back(std::move(m));
        }
        std::sort(cr.matches.begin(), cr.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    std::unordered_map<std::string, size_t> match_idx;
    for (size_t i = 0; i < cr.matches.size(); ++i) match_idx[cr.matches[i].key] = i;

    std::vector<bool> stage0_state_fires(n, false);
    for (size_t i = 0; i < n; ++i) {
        const auto& def = defs.intents[i];
        if (!def.has_text() && def.has_trigger() && def.stage == 0) {
            const bool fires = evaluate_trigger(def.trigger, unit_state, act);
            stage0_state_fires[i] = fires;
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    bool has_modulators = false;
    for (const auto& def : defs.intents) {
        if (!def.modulators.empty()) { has_modulators = true; break; }
    }
    if (has_modulators && !cr.matches.empty()) {
        std::vector<float> cur_score(n, 0.0f);
        for (size_t i = 0; i < n; ++i) {
            const auto& def = defs.intents[i];
            auto mit = match_idx.find(def.key);
            if (mit != match_idx.end()) cur_score[i] = cr.matches[mit->second].base_score;
            else if (!def.has_text() && def.stage == 0 && stage0_state_fires[i]) cur_score[i] = 1.0f;
        }
        for (int pass = 0; pass < defs.modulation_passes; ++pass) {
            const std::vector<float> prev_score = cur_score;
            for (size_t i = 0; i < n; ++i) {
                const auto& def = defs.intents[i];
                auto mit = match_idx.find(def.key);
                if (mit == match_idx.end() || def.modulators.empty()) continue;
                float total_delta = 0.0f;
                std::vector<ScoreAdjustment> adjs;
                for (const auto& mod : def.modulators) {
                    if (mod.source == ModulatorSource::Intent) {
                        auto sit = def_idx.find(mod.key);
                        if (sit == def_idx.end()) continue;
                        const size_t s_idx = sit->second;
                        if (mod.same_clause && !defs.intents[s_idx].has_text()) continue;
                        const float src_s = prev_score[s_idx];
                        if (src_s < mod.min_score) continue;
                        if (mod.require_accepted && src_s < defs.intents[s_idx].threshold) continue;
                        const float contrib = mod.delta + mod.weight * src_s;
                        total_delta += contrib;
                        adjs.push_back({mod.key, "intent", contrib});
                    } else {
                        TriggerCondition tc{mod.key, mod.state_op, mod.state_value, ConditionSource::State, 0.0f};
                        if (evaluate_condition(tc, unit_state, act)) {
                            total_delta += mod.delta;
                            adjs.push_back({mod.key, "state", mod.delta});
                        }
                    }
                }
                cur_score[i] = std::max(-1.0f, std::min(1.0f, cr.matches[mit->second].base_score + total_delta));
                if (pass + 1 == defs.modulation_passes) {
                    auto& m = cr.matches[mit->second];
                    m.score       = cur_score[i];
                    m.accepted    = (m.score >= def.threshold);
                    m.adjustments = std::move(adjs);
                }
            }
        }
        std::sort(cr.matches.begin(), cr.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    for (auto& m : cr.matches) {
        const IntentDefinition* def = defs.find(m.key);
        m.stage = def ? def->stage : 0;
        if (def && !def->has_trigger()) act[m.key] = IntentActivation{m.accepted, m.score};
    }

    for (size_t idx : defs.evaluation_order) {
        const auto& def = defs.intents[idx];
        if (!def.has_trigger()) continue;
        const bool fires = (!def.has_text() && def.stage == 0)
                               ? stage0_state_fires[idx]
                               : evaluate_trigger(def.trigger, unit_state, act);
        if (def.has_text()) {
            IntentMatch* m = nullptr;
            for (auto& x : cr.matches)
                if (x.key == def.key) { m = &x; break; }
            if (m) {
                if (!fires)           m->accepted = false;
                else if (m->accepted) m->source   = IntentSource::Hybrid;
                act[def.key] = IntentActivation{m->accepted, m->score};
            } else {
                act[def.key] = IntentActivation{false, 0.0f};
            }
        } else {
            if (fires) {
                IntentMatch m;
                m.key = def.key; m.raw_score = 1.0f; m.base_score = 1.0f; m.score = 1.0f;
                m.threshold = def.threshold; m.accepted = true; m.source = IntentSource::State;
                m.role = def.role; m.metadata = def.metadata; m.stage = def.stage;
                cr.state_matches.push_back(std::move(m));
            }
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    std::sort(cr.state_matches.begin(), cr.state_matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) {
                  if (a.stage != b.stage) return a.stage > b.stage;
                  return a.key < b.key;
              });

    std::vector<IntentMatch> accepted;
    for (const auto& m : cr.matches)       if (m.accepted) accepted.push_back(m);
    for (const auto& m : cr.state_matches) accepted.push_back(m);
    if (!accepted.empty()) {
        cr.primary_intent = accepted.front().key;
        cr.confidence     = accepted.front().score;
    }
    cr.state = enricher.enrich(accepted, unit_state);
    truncate_top_k(cr.matches, top_k);
    return cr;
}

} // namespace

IntentRecognizer::IntentRecognizer(EmbeddingAdapter::Ptr adapter,
                                   std::shared_ptr<const IntentDefinitionSet> defs)
    : adapter_(std::move(adapter)), defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
    classifier_ = std::make_shared<IntentClassifier>(adapter_, defs_);
    enricher_   = std::make_shared<StateEnricher>(defs_);
    top_k_.store(defs_->default_top_k, std::memory_order_relaxed);
}

bool IntentRecognizer::build_prototypes(std::string* error_out) {
    return classifier_->build_prototypes(error_out);
}
bool IntentRecognizer::save_prototypes(const std::string& path) const {
    return classifier_->save_prototypes(path);
}
bool IntentRecognizer::load_prototypes(const std::string& path) {
    return classifier_->load_prototypes(path);
}

IntentResult IntentRecognizer::last_result() const {
    std::lock_guard<std::mutex> lock(last_mutex_);
    return last_;
}

IntentResult IntentRecognizer::process(const IntentQuery& query) {
    const auto t0 = std::chrono::steady_clock::now();
    IntentResult r;
    const bool is_enabled = enabled_.load(std::memory_order_acquire);
    r.enabled = is_enabled;
    r.state   = query.state;

    if (!is_enabled) {
        r.status = IntentStatus::Disabled;
        r.mode   = "disabled";
        std::lock_guard<std::mutex> lock(last_mutex_);
        last_ = r;
        return r;
    }

    // [0] Pre-filter Tahap 1: pemecahan klausa + ekstraksi cue (SPOK/role cues)
    SystemState working_state = query.state;
    if (query.has_text()) {
        TextPreprocessor prep(defs_->preprocessing);
        r.clauses = prep.process(query.text);
        for (const auto& cl : r.clauses) {
            for (const auto& [ck, cv] : cl.extracted_cues) {
                if (!working_state.has(ck)) working_state.set(ck, cv);
            }
        }
    }

    r.mode = query.has_text()
                 ? (query.has_state() ? "hybrid" : "text")
                 : (query.has_state() ? "state" : "none");

    const int k = query.top_k > 0 ? query.top_k : top_k_.load(std::memory_order_acquire);

    // Semua intent mulai dengan status "tidak aktif".
    ActivationMap act;
    for (const auto& def : defs_->intents) act.emplace(def.key, IntentActivation{});

    bool has_text_intents = false;
    for (const auto& def : defs_->intents) {
        if (def.has_text()) { has_text_intents = true; break; }
    }

    // [1] Klasifikasi teks (tahap 0) — skor seluruh kandidat sebelum gate & top-K
    IntentClassifier::ClassificationOutput cls;
    if (query.has_text() && has_text_intents) {
        if (!adapter_ || !adapter_->ready()) {
            r.status = IntentStatus::NotReady;
            r.error_message = "embedding adapter belum siap; jalur teks dilewati";
        } else if (!classifier_->has_prototypes()) {
            r.status = IntentStatus::NotReady;
            r.error_message = "prototype intent teks belum dibangun; jalur teks dilewati";
        } else {
            cls = classifier_->classify_clauses(r.clauses, 0);
            r.matches = std::move(cls.matches);
            if (r.matches.empty()) {
                r.status = IntentStatus::EmbeddingFailed;
                r.error_message = "embedding query gagal";
            }
        }
    }

    const size_t n = defs_->intents.size();
    std::unordered_map<std::string, size_t> def_idx;
    def_idx.reserve(n);
    for (size_t i = 0; i < n; ++i) def_idx[defs_->intents[i].key] = i;

    std::unordered_map<std::string, size_t> match_idx;
    for (size_t i = 0; i < r.matches.size(); ++i) match_idx[r.matches[i].key] = i;

    // [1.5] Evaluasi awal state-only stage 0 agar bisa memodulasi intent teks di [2]
    std::vector<bool> stage0_state_fires(n, false);
    for (size_t i = 0; i < n; ++i) {
        const auto& def = defs_->intents[i];
        if (!def.has_text() && def.has_trigger() && def.stage == 0) {
            const bool fires = evaluate_trigger(def.trigger, working_state, act);
            stage0_state_fires[i] = fires;
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    // [2] Modulasi sinkron (saling menguatkan & melemahkan antar-intent / state)
    bool has_modulators = false;
    for (const auto& def : defs_->intents) {
        if (!def.modulators.empty()) { has_modulators = true; break; }
    }
    if (has_modulators && !r.matches.empty()) {
        std::vector<float> cur_score(n, 0.0f);
        std::vector<int>   best_clause(n, -1);
        for (size_t i = 0; i < n; ++i) {
            const auto& def = defs_->intents[i];
            auto mit = match_idx.find(def.key);
            if (mit != match_idx.end()) {
                cur_score[i]   = r.matches[mit->second].base_score;
                best_clause[i] = r.matches[mit->second].matched_clause;
            } else if (!def.has_text() && def.stage == 0 && stage0_state_fires[i]) {
                cur_score[i] = 1.0f;
            }
        }

        for (int pass = 0; pass < defs_->modulation_passes; ++pass) {
            const std::vector<float> prev_score = cur_score;
            for (size_t i = 0; i < n; ++i) {
                const auto& def = defs_->intents[i];
                auto mit = match_idx.find(def.key);
                if (mit == match_idx.end() || def.modulators.empty()) continue;

                float total_delta = 0.0f;
                std::vector<ScoreAdjustment> adjs;
                for (const auto& mod : def.modulators) {
                    if (mod.source == ModulatorSource::Intent) {
                        auto sit = def_idx.find(mod.key);
                        if (sit == def_idx.end()) continue;
                        const size_t s_idx = sit->second;
                        float src_s = prev_score[s_idx];

                        if (mod.same_clause) {
                            const int tc = best_clause[i];
                            auto pit = cls.per_clause_scores.find(mod.key);
                            if (tc < 0 || pit == cls.per_clause_scores.end() ||
                                static_cast<size_t>(tc) >= pit->second.size()) {
                                continue;
                            }
                            src_s = pit->second[static_cast<size_t>(tc)];
                        }

                        if (src_s < mod.min_score) continue;
                        if (mod.require_accepted && src_s < defs_->intents[s_idx].threshold) continue;
                        const float contrib = mod.delta + mod.weight * src_s;
                        total_delta += contrib;
                        adjs.push_back({mod.key, "intent", contrib});
                    } else {
                        TriggerCondition tc{mod.key, mod.state_op, mod.state_value, ConditionSource::State, 0.0f};
                        if (evaluate_condition(tc, working_state, act)) {
                            total_delta += mod.delta;
                            adjs.push_back({mod.key, "state", mod.delta});
                        }
                    }
                }
                const float base = r.matches[mit->second].base_score;
                cur_score[i] = std::max(-1.0f, std::min(1.0f, base + total_delta));
                if (pass + 1 == defs_->modulation_passes) {
                    auto& m = r.matches[mit->second];
                    m.score       = cur_score[i];
                    m.accepted    = (m.score >= def.threshold);
                    m.adjustments = std::move(adjs);
                }
            }
        }
        std::sort(r.matches.begin(), r.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    // Intent teks tanpa trigger langsung final; hybrid menunggu trigger-nya.
    for (auto& m : r.matches) {
        const IntentDefinition* def = defs_->find(m.key);
        m.stage = def ? def->stage : 0;
        if (def && !def->has_trigger()) {
            act[m.key] = IntentActivation{m.accepted, m.score};
        }
    }

    // [3] Evaluasi trigger dalam urutan topologis (dependensi sudah final).
    for (size_t idx : defs_->evaluation_order) {
        const auto& def = defs_->intents[idx];
        if (!def.has_trigger()) continue;

        const bool fires = (!def.has_text() && def.stage == 0)
                               ? stage0_state_fires[idx]
                               : evaluate_trigger(def.trigger, working_state, act);

        if (def.has_text()) {
            IntentMatch* m = nullptr;
            for (auto& x : r.matches)
                if (x.key == def.key) { m = &x; break; }

            if (m) {
                if (!fires)          m->accepted = false;
                else if (m->accepted) m->source  = IntentSource::Hybrid;
                act[def.key] = IntentActivation{m->accepted, m->score};
            } else {
                // Tidak masuk top-K / prototype gagal → tidak aktif.
                act[def.key] = IntentActivation{false, 0.0f};
            }
        } else {
            if (fires) {
                IntentMatch m;
                m.key       = def.key;
                m.raw_score  = 1.0f;
                m.base_score = 1.0f;
                m.score     = 1.0f;
                m.threshold = def.threshold;
                m.accepted  = true;
                m.source    = IntentSource::State;
                m.role       = def.role;
                m.metadata  = def.metadata;
                m.stage     = def.stage;
                r.state_matches.push_back(std::move(m));
            }
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    // State matches: paling spesifik (stage terdalam) dulu.
    std::sort(r.state_matches.begin(), r.state_matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) {
                  if (a.stage != b.stage) return a.stage > b.stage;
                  return a.key < b.key;
              });

    // [3] Accepted: teks dulu (intent pengguna), lalu sinyal state.
    std::vector<IntentMatch> accepted;
    for (const auto& m : r.matches)
        if (m.accepted) accepted.push_back(m);
    for (const auto& m : r.state_matches)
        accepted.push_back(m);

    if (!accepted.empty()) {
        r.primary_intent = accepted.front().key;
        r.confidence     = accepted.front().score;
    }
    for (const auto& m : accepted)
        r.max_stage = std::max(r.max_stage, m.stage);

    // [4] Enrich (termasuk cue yang diekstrak). Enricher menerapkan stage terdalam lebih dulu.
    r.state = enricher_->enrich(accepted, working_state);

    // [4.5] Evaluasi berurutan per klausa (multi-question) dengan cue inheritance berbasis attention
    if (query.has_text() && !r.clauses.empty() && defs_->preprocessing.multi_question.evaluate_per_unit) {
        const size_t start_pos = (r.clauses.size() > 1 && r.clauses[0].is_full_text) ? 1 : 0;
        std::vector<std::map<std::string, std::string>> unit_cues(r.clauses.size());
        for (size_t c = start_pos; c < r.clauses.size(); ++c) {
            unit_cues[c] = r.clauses[c].extracted_cues;
        }
        if (defs_->clause_attention.enabled && defs_->clause_attention.inherit_cues &&
            cls.clause_attentions.size() == r.clauses.size()) {
            for (size_t c = start_pos; c < r.clauses.size(); ++c) {
                // Urutkan link berdasarkan bobot attention tertinggi; cue lokal tidak pernah ditimpa.
                auto links = cls.clause_attentions[c];
                std::sort(links.begin(), links.end(),
                          [](const ClauseAttentionLink& a, const ClauseAttentionLink& b) {
                              return a.weight > b.weight;
                          });
                for (const auto& link : links) {
                    if (link.weight < defs_->clause_attention.min_cue_attention) continue;
                    if (link.source_clause >= r.clauses.size()) continue;
                    for (const auto& [ck, cv] : r.clauses[link.source_clause].extracted_cues) {
                        if (unit_cues[c].find(ck) == unit_cues[c].end()) {
                            unit_cues[c].emplace(ck, cv);
                        }
                    }
                }
            }
        }

        const bool has_text_matches = !r.matches.empty();
        for (size_t c = start_pos; c < r.clauses.size(); ++c) {
            const auto& atts = (c < cls.clause_attentions.size())
                                   ? cls.clause_attentions[c]
                                   : std::vector<ClauseAttentionLink>{};
            r.clause_results.push_back(evaluate_unit_clause(
                *defs_, *enricher_, def_idx, r.clauses[c], c, c - start_pos,
                unit_cues[c], atts, query.state, cls, has_text_matches, k));
        }
    }

    // [5] Terapkan batas top-K SETELAH gate & dependensi dievaluasi,
    //     dengan memprioritaskan match yang accepted lalu urutan skor.
    truncate_top_k(r.matches, k);

    r.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    {
        std::lock_guard<std::mutex> lock(last_mutex_);
        last_ = r;
    }
    return r;
}

} // namespace simulacrum::intent