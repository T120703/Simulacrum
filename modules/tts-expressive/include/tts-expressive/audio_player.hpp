#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace simulacrum::tts {

class AudioPlayer {
public:
    AudioPlayer();
    ~AudioPlayer();

    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    bool open(int32_t sample_rate, const std::string& alsa_device = "default");
    bool write(const float* samples, size_t count, const std::atomic<bool>* abort_sig = nullptr);
    void drain();
    void close_immediate();

    bool is_open() const;
    int32_t sample_rate() const { return sample_rate_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    int32_t sample_rate_ = 0;
};

} // namespace simulacrum::tts
