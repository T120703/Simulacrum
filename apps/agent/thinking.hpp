#pragma once
#include "conversation.hpp"
#include <condition_variable>
#include <thread>

namespace simulacrum::agent {

// Internal application adapter. The coordinator owns the shared Voluntas agenda.
class ThinkingLoop {
public:
    using Id = consilium::voluntas::IntentionId;
    using Generate = std::function<std::string(const machina::GenerateRequest&)>;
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
    std::string status() const;
    std::string respond(const Turn&, const Generate& speaker,
                        std::shared_ptr<std::atomic<bool>> cancel = {});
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
    std::thread worker_;

    int64_t last_speaker_ms_ = 0;
    bool resting_ = false;
    int64_t idle_ms() const;
    bool start_spontaneous(int64_t quiet);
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
