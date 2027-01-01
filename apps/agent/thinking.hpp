#pragma once
#include "conversation.hpp"
#include "orchestrator.hpp"
#include <atomic>
#include <condition_variable>
#include <thread>

namespace simulacrum::agent {

struct ThinkingSnapshot {
    uint64_t revision = 0;
    std::string state;       // "idle", "resting", "active", "assisting", "error"
    std::string last_route;  // "-", "direct", "intent-assist", "speaker-assist"
    consilium::voluntas::IntentionId active_id = 0;
    size_t active_step = 0;
    std::string active_mode; // "scheduled", "remember", "explore", "daydream", "assist"
    std::string agenda;
    size_t open_tasks = 0, completed_tasks = 0, blocked_tasks = 0, assist_tasks = 0;
    std::string failure;
};

struct BackgroundTaskInfo {
    consilium::voluntas::IntentionId id = 0;
    std::string goal;
    std::string status; // "pending" | "active" | "paused" | "completed" | "blocked" | "cancelled"
    bool paused = false;
    int urgency = 1;
    size_t done_steps = 0;
    size_t total_steps = 0;
    size_t step_index = 0;
    std::string conclusion;
    std::vector<std::string> open_gaps;
};

// Internal application adapter. The coordinator owns the shared Voluntas agenda.
class ThinkingLoop {
public:
    using Id = consilium::voluntas::IntentionId;
    using Generate = std::function<std::string(const machina::GenerateRequest&)>;
    using StatusCallback = std::function<void(const std::string&)>;
    struct Clocks {
        std::function<int64_t()> wall_ms;
        std::function<int64_t()> active_ms;
        std::function<int64_t()> idle_ms;
    };
    ThinkingLoop(Conversation&, size_t budget, Generate, Clocks clocks = {});
    ~ThinkingLoop();
    ThinkingLoop(const ThinkingLoop&) = delete;
    ThinkingLoop& operator=(const ThinkingLoop&) = delete;

    Id schedule(const std::string& focus, bool urgent = false,
                std::chrono::milliseconds delay = {});
    Id schedule_background_task(const std::string& input,
                                const std::string& goal = {},
                                int urgency = 1);
    bool pause_task(Id id = 0);
    bool resume_task(Id id = 0);
    bool cancel_task(Id id = 0);
    bool reprioritize_task(Id id, int urgency);
    std::vector<BackgroundTaskInfo> list_background_tasks(bool include_closed = true) const;
    std::string format_tasks_status() const;
    void set_background_worker(Orchestrator::WorkerExecutor custom_worker);

    std::string status() const;
    uint64_t ui_revision() const { return ui_revision_.load(std::memory_order_acquire); }
    ThinkingSnapshot snapshot() const;
    OrchestratorReport orchestrate(const Turn&, const OrchestrationRequest&,
                                   std::shared_ptr<std::atomic<bool>> cancel = {},
                                   Orchestrator::WorkerExecutor custom_worker = {});
    std::string respond(const Turn&, const Generate& speaker,
                        std::shared_ptr<std::atomic<bool>> cancel = {},
                        StatusCallback on_status = {});
    // Acquiring the device does not pause the logical intention.
    class SpeakerSlot {
        ThinkingLoop& owner_;
    public:
        explicit SpeakerSlot(ThinkingLoop&);
        ~SpeakerSlot();
        SpeakerSlot(const SpeakerSlot&) = delete;
        SpeakerSlot& operator=(const SpeakerSlot&) = delete;
    };

private:
    Conversation& conversation_;
    consilium::voluntas::IVoluntasEngine& agenda_;
    const size_t budget_;
    Generate generate_;
    Clocks clocks_;
    const int64_t ttl_ms_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::shared_ptr<std::atomic<bool>> abort_;
    bool stopping_ = false;
    unsigned speakers_ = 0;
    Id active_ = 0;
    std::string failure_;
    std::atomic<bool> assisting_{false};
    std::atomic<uint64_t> ui_revision_{1};
    std::string last_route_ = "-";
    std::string consolidation_mode_;
    std::set<std::string> failed_consolidation_;
    Orchestrator::WorkerExecutor bg_worker_;
    std::unordered_map<Id, uint64_t> bg_rr_order_;
    uint64_t bg_rr_tick_ = 0;
    bool active_multitask_ = false;
    std::thread worker_;

    int64_t last_speaker_ms_ = 0;
    bool resting_ = false;
    int64_t idle_ms() const;
    bool start_spontaneous(int64_t quiet);
    bool step_background_multitask(std::unique_lock<std::mutex>& lock);
    bool consolidate_memory(std::unique_lock<std::mutex>& lock);
    bool consolidate_history_step(std::unique_lock<std::mutex>& lock);
    bool associate_episode_step(std::unique_lock<std::mutex>& lock);
    int64_t now_ms() const;
    int64_t active_ms() const;
    void recover();
    std::string assist(const Turn&, const std::string& topic,
                       const std::shared_ptr<std::atomic<bool>>& cancel);
    void check_turn(const Turn&) const;
    bool evaluate(consilium::voluntas::AgendaItem&, bool restarting);
    void run();
    machina::GenerateRequest prepare(const consilium::voluntas::AgendaItem&) const;
};
}
