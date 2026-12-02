#include "cognitive/cognitive_store.hpp"
#include "cognitive/decision_policy.hpp"
#include "cognitive/difficulty_estimator.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace simulacrum::cognitive;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("cognitive-s1-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class MockMemoryExpProvider final : public ExperienceMemoryProvider {
public:
    std::vector<MemoryExperienceHint> hints;
    std::vector<MemoryExperienceHint> query_experience(
            const std::string&, const std::string&, size_t) const override {
        return hints;
    }
};

void test_difficulty_from_experience_and_branching() {
    TempDir tmp;
    CognitiveStore store;
    std::string err;
    require(store.open((tmp.path / "cognitive.sqlite").string(), err), "open store: " + err);

    // 1. Simpan pengalaman mudah (sukses, 2 step, 0 cabang)
    TaskExperience easy_exp;
    easy_exp.goal_title   = "Cek status git repository";
    easy_exp.topic_id     = "T-GIT";
    easy_exp.steps_taken  = 2;
    easy_exp.branch_count = 0;
    easy_exp.succeeded    = true;
    require(store.record_experience(easy_exp) > 0, "record easy exp");

    // 2. Simpan pengalaman bercabang (sukses tapi 2 cabang -> historis sulit)
    TaskExperience hard_exp;
    hard_exp.goal_title   = "Refactor linker cmake modul sqlite";
    hard_exp.topic_id     = "T-BUILD";
    hard_exp.steps_taken  = 7;
    hard_exp.branch_count = 2;
    hard_exp.succeeded    = true;
    require(store.record_experience(hard_exp) > 0, "record hard exp");

    auto mem_prov = std::make_shared<MockMemoryExpProvider>();
    DifficultyEstimator est(&store, mem_prov);

    auto e_easy = est.estimate_initial("Cek status git repository sekarang", "", "T-GIT");
    require(e_easy.difficulty == DifficultyClass::Easy && e_easy.ease >= 0.70f,
            "tugas dengan pengalaman mudah 2 step harus dinilai Easy");

    auto e_hard = est.estimate_initial("Refactor linker cmake modul sqlite", "", "T-BUILD");
    require(e_hard.difficulty == DifficultyClass::Hard && e_hard.ease <= 0.30f,
            "tugas dengan pengalaman bercabang harus dinilai Hard");

    // 3. Tugas baru (novel) dimulai Medium, lalu melahirkan cabang -> wajib turun menjadi Hard!
    auto e_novel = est.estimate_initial("Investigasi protokol baru", "", "T-NEW");
    require(e_novel.difficulty == DifficultyClass::Medium, "tugas baru = Medium");

    GoalTask g;
    g.title      = "Investigasi protokol baru";
    g.ease       = e_novel.ease;
    g.difficulty = e_novel.difficulty;
    g.goal_id    = store.create_goal(g);
    require(g.goal_id > 0, "create goal");

    est.escalate_on_branch(g, 2);
    auto reloaded = store.get_goal(g.goal_id);
    require(reloaded.has_value() &&
            reloaded->branch_count == 2 &&
            reloaded->difficulty == DifficultyClass::Hard &&
            reloaded->ease <= 0.25f,
            "percabangan tugas harus langsung mengkategorikan goal menjadi Hard di DB");
}

void test_personality_easy_first_vs_priority_driven() {
    GoalTask g_hard;
    g_hard.goal_id      = 1;
    g_hard.title        = "Perbaiki bug besar bercabang";
    g_hard.importance   = 0.90f;
    g_hard.ease         = 0.15f;
    g_hard.difficulty   = DifficultyClass::Hard;
    g_hard.branch_count = 2;

    GoalTask g_easy;
    g_easy.goal_id    = 2;
    g_easy.title      = "Rapikan format komentar ringan";
    g_easy.importance = 0.40f;
    g_easy.ease       = 0.92f;
    g_easy.difficulty = DifficultyClass::Easy;

    std::unordered_map<int64_t, GoalTask> goals = {{1, g_hard}, {2, g_easy}};

    AgendaIntention i_hard;
    i_hard.intention_id   = 10;
    i_hard.kind           = IntentionKind::AdvanceGoal;
    i_hard.linked_goal_id = 1;
    i_hard.urgency        = 0.55f;

    AgendaIntention i_easy;
    i_easy.intention_id   = 11;
    i_easy.kind           = IntentionKind::AdvanceGoal;
    i_easy.linked_goal_id = 2;
    i_easy.urgency        = 0.50f;

    PersonalityDecisionPolicy policy;
    AffectContext low_energy;
    low_energy.dimensions = {{"valence", -0.10f}, {"arousal", 0.25f}};

    // Persona A: Quick-Win / Easy-First
    CognitiveTraits quick_win;
    quick_win.priority_discipline  = 0.25f;
    quick_win.quick_win_bias       = 0.90f;
    quick_win.emotional_volatility = 0.60f;

    auto sel_a = policy.select_next_intention({i_hard, i_easy}, goals, quick_win, low_energy, 1000);
    require(sel_a.has_selection && sel_a.intention_id == 11,
            "persona quick-win harus memilih tugas mudah (#11) terlebih dahulu");

    // Persona B: Priority-Driven dengan energi positif tinggi
    CognitiveTraits driven;
    driven.priority_discipline  = 0.95f;
    driven.quick_win_bias       = 0.10f;
    driven.emotional_volatility = 0.50f;

    AffectContext high_energy;
    high_energy.dimensions = {{"valence", 0.65f}, {"arousal", 0.75f}};

    auto sel_b = policy.select_next_intention({i_hard, i_easy}, goals, driven, high_energy, 1000);
    require(sel_b.has_selection && sel_b.intention_id == 10,
            "persona priority-driven harus memilih tugas prioritas tinggi (#10)");
}

void test_reply_defer_timeout_escalation_and_no_reply() {
    PersonalityDecisionPolicy policy;
    CognitiveTraits traits;
    traits.priority_discipline        = 0.70f;
    traits.quick_win_bias             = 0.45f;
    traits.social_responsiveness      = 0.45f;
    traits.silence_threshold          = 0.30f;
    traits.default_reply_max_defer_ms = 20000;
    traits.allow_deferred_reply       = true;
    traits.allow_silence              = true;

    AffectContext calm;
    calm.dimensions = {{"valence", 0.0f}, {"arousal", 0.35f}};

    // 1. Komentar pasif ("hmm") -> NoReply (diam)
    AgendaIntention passive_reply;
    passive_reply.intention_id       = 100;
    passive_reply.kind               = IntentionKind::ReplyUser;
    passive_reply.cue_text           = "hmm";
    passive_reply.urgency            = 0.10f;
    passive_reply.social_expectation = 0.15f;
    passive_reply.ease_snapshot      = 0.50f;

    auto d_silent = policy.evaluate_incoming_reply(passive_reply, {}, {}, traits, calm, 1000);
    require(d_silent.kind == ReplyDecisionKind::NoReply,
            "komentar pasif di bawah silence_threshold harus menghasilkan NoReply");

    // 2. Pesan yang memicu Goal kerja penting -> DeferReply berbatas waktu (20s)
    GoalTask g_work;
    g_work.goal_id    = 5;
    g_work.title      = "Periksa file log error";
    g_work.importance = 0.90f;
    g_work.ease       = 0.75f;
    g_work.difficulty = DifficultyClass::Easy;

    std::unordered_map<int64_t, GoalTask> goals = {{5, g_work}};

    AgendaIntention work_int;
    work_int.intention_id   = 101;
    work_int.kind           = IntentionKind::AdvanceGoal;
    work_int.linked_goal_id = 5;
    work_int.urgency        = 0.80f;

    AgendaIntention reply_int;
    reply_int.intention_id       = 102;
    reply_int.kind               = IntentionKind::ReplyUser;
    reply_int.linked_goal_id     = 5;
    reply_int.cue_text           = "Cek error di log lalu kabari";
    reply_int.urgency            = 0.50f;
    reply_int.social_expectation = 0.65f;

    auto d_defer = policy.evaluate_incoming_reply(reply_int, {work_int}, goals, traits, calm, 1000);
    require(d_defer.kind == ReplyDecisionKind::DeferReply && d_defer.max_defer_ms == 20000,
            "niat kerja lebih kuat harus menunda balasan dengan batas waktu 20000ms");

    // 3. Simulasikan reply_int masuk status Deferred dari t=1000, batas waktu t=21000
    reply_int.status              = IntentionStatus::Deferred;
    reply_int.defer_started_at_ms = 1000;
    reply_int.defer_until_ms      = 6000;
    reply_int.max_defer_ms        = 20000;

    // Sebelum batas waktu (t=3000): kerja #101 dipilih dulu, earliest_wake_ms tercatat 6000
    auto s_before = policy.select_next_intention({work_int, reply_int}, goals, traits, calm, 3000);
    require(s_before.has_selection && s_before.intention_id == 101 && !s_before.forced_by_timeout,
            "sebelum batas waktu, tugas kerja berjalan dulu");
    require(s_before.earliest_wake_ms == 6000, "earliest_wake_ms mengarah ke waktu bangun penundaan");

    // Tepat saat batas waktu habis (t=21000): reply_int WAJIB menang dengan forced_by_timeout!
    auto s_expired = policy.select_next_intention({work_int, reply_int}, goals, traits, calm, 21000);
    require(s_expired.has_selection && s_expired.intention_id == 102 && s_expired.forced_by_timeout,
            "saat batas waktu penundaan habis, ReplyUser wajib dieksekusi (forced_by_timeout)");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"DifficultyEstimator dari memori pengalaman & eskalasi percabangan",
         test_difficulty_from_experience_and_branching},
        {"PersonalityDecisionPolicy easy-first vs priority-driven",
         test_personality_easy_first_vs_priority_driven},
        {"Reply decision: NoReply, DeferReply, & forced timeout escalation",
         test_reply_defer_timeout_escalation_and_no_reply},
    };

    int failed = 0;
    std::cout << "=== COGNITIVE CORE STAGE 1 TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try {
            fn();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
