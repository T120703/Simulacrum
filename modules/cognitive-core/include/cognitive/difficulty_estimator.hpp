#pragma once

#include "cognitive/cognitive_store.hpp"
#include "cognitive/cognitive_types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::cognitive {

// Hint pengalaman dari sistem memori eksternal (mis. MemoryStore::search di agent-app)
struct MemoryExperienceHint {
    std::string kind;             // "procedure" | "state" | "episode" | "fact" | ...
    float       similarity      = 0.0f; // [0..1]
    bool        has_conflict    = false;
    bool        mentions_branch = false;
};

// Interface opsional agar cognitive-core tetap mandiri tanpa bergantung keras ke modules/memory
class ExperienceMemoryProvider {
public:
    using Ptr = std::shared_ptr<ExperienceMemoryProvider>;
    virtual ~ExperienceMemoryProvider() = default;

    virtual std::vector<MemoryExperienceHint> query_experience(
        const std::string& query_text,
        const std::string& topic_id,
        size_t top_k = 5) const = 0;
};

struct DifficultyEstimate {
    float           ease                 = 0.50f; // [0..1], 1=sangat mudah, 0=sangat sulit
    DifficultyClass difficulty           = DifficultyClass::Medium;
    size_t          matched_experiences  = 0;
    size_t          matched_memory_hints = 0;
    std::string     reason;
};

// Penilai tingkat kemudahan/kesulitan GoalTask berdasarkan:
// 1. Memori pengalaman tugas historis (task_experiences + MemoryStore opsional)
// 2. Percabangan dinamis: jika tugas melahirkan cabang (sub-goal), otomatis dikategorikan Sulit!
class DifficultyEstimator {
public:
    explicit DifficultyEstimator(CognitiveStore* store = nullptr,
                                 ExperienceMemoryProvider::Ptr memory_provider = nullptr,
                                 CognitiveLogSink log_sink = nullptr);

    void configure(CognitiveStore* store,
                   ExperienceMemoryProvider::Ptr memory_provider = nullptr,
                   CognitiveLogSink log_sink = nullptr);

    // Estimasi awal saat GoalTask baru dibentuk
    DifficultyEstimate estimate_initial(const std::string& title,
                                        const std::string& description = "",
                                        const std::string& topic_id = "") const;

    // Dipanggil ketika suatu GoalTask melahirkan sub-goal / cabang baru:
    // menaikkan branch_count, menurunkan ease <= 0.25, & menandai DifficultyClass::Hard.
    void escalate_on_branch(GoalTask& goal, int added_branches = 1) const;

    // Catat hasil akhir GoalTask ke task_experiences sebagai bahan pembelajaran tugas berikutnya
    int64_t record_outcome(const GoalTask& goal, int64_t duration_ms = 0) const;

private:
    CognitiveStore*               store_ = nullptr;
    ExperienceMemoryProvider::Ptr memory_provider_;
    CognitiveLogSink              log_sink_;
};

} // namespace simulacrum::cognitive
