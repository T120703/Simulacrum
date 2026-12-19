#pragma once

#include "cognitive/store/domain_types.hpp"
#include "cognitive/difficulty_estimator/difficulty_estimator.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::cognitive {

// Persistensi SQLite untuk GoalTask, GoalStep, AgendaIntention, TaskExperience, & ProactiveOutbox.
class CognitiveStore : public IExperienceRepository {
public:
    CognitiveStore() = default;
    ~CognitiveStore() override;

    CognitiveStore(const CognitiveStore&) = delete;
    CognitiveStore& operator=(const CognitiveStore&) = delete;

    bool open(const std::string& db_path, std::string& error_out, CognitiveLogSink log_sink = nullptr);
    void close();
    bool is_open() const noexcept { return db_ != nullptr; }
    bool is_available() const override { return is_open(); }

    bool transaction(const std::function<bool()>& operation);

    // --- GoalTask CRUD ---
    int64_t                 create_goal(const GoalTask& goal);
    bool                    update_goal(const GoalTask& goal);
    std::optional<GoalTask> get_goal(int64_t goal_id) const;
    std::vector<GoalTask>   list_goals(bool active_only = true, int64_t parent_goal_id = -1,
                                       bool user_work_only = false) const;

    int64_t create_atomic_intent(const AtomicIntent& intent);
    bool update_atomic_intent(const AtomicIntent& intent);
    std::vector<AtomicIntent> list_atomic_intents(int64_t goal_id, size_t limit = 20) const;
    int64_t record_observation(const ExecutionObservation& observation);
    std::vector<ExecutionObservation> list_observations(int64_t goal_id, size_t limit = 20) const;

    int64_t create_handoff(const TaskHandoff& handoff);
    bool update_handoff(const TaskHandoff& handoff);
    std::optional<TaskHandoff> get_handoff_for_goal(int64_t goal_id) const;
    std::vector<TaskHandoff> list_handoffs(int64_t goal_id = 0) const;

    std::vector<GoalTask> session_work_roots(const std::string& session) const;
    int64_t referenced_work(const std::string& session) const;
    bool select_work(const std::string& session, int64_t goal_id);

    // --- GoalStep ---
    int64_t               append_step(const GoalStep& step);
    std::vector<GoalStep> list_steps(int64_t goal_id, size_t limit = 10) const;

    // --- AgendaIntention CRUD ---
    int64_t                        create_intention(const AgendaIntention& intention);
    bool                           update_intention(const AgendaIntention& intention);
    std::optional<AgendaIntention> get_intention(int64_t intention_id) const;
    std::vector<AgendaIntention>   list_intentions(bool active_or_deferred_only = true,
                                                   const std::string& session_id = "") const;

    // --- TaskExperience (Memori Pengalaman Kerja untuk DifficultyEstimator) ---
    int64_t                     record_experience(const TaskExperience& exp) override;
    std::vector<TaskExperience> find_similar_experiences(const std::string& query_text,
                                                         const std::string& topic_id = "",
                                                         size_t limit = 5) const override;

    // --- ProactiveOutbox ---
    int64_t                          push_outbox(const ProactiveOutboxItem& item);
    std::vector<ProactiveOutboxItem> pop_undelivered_outbox(const std::string& session_id = "",
                                                            size_t limit = 10);
    size_t                           undelivered_outbox_count(const std::string& session_id = "") const;

    static float lexical_jaccard(const std::string& a, const std::string& b);

private:
    static bool migrate_schema_locked(sqlite3* db, std::string& error);
    mutable std::recursive_mutex mutex_;
    sqlite3*           db_ = nullptr;
    CognitiveLogSink   log_sink_;
};

} // namespace simulacrum::cognitive
