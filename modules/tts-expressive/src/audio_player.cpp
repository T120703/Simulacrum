#include "tts-expressive/audio_player.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#ifdef TTS_EXPRESSIVE_HAS_ALSA
#include <alsa/asoundlib.h>
#endif

#if !defined(_WIN32)
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace simulacrum::tts {

namespace {
bool executable_exists(const char* name) {
#if !defined(_WIN32)
    const char* path_env = std::getenv("PATH");
    if (!path_env) return false;
    std::string paths(path_env);
    size_t start = 0;
    while (start <= paths.size()) {
        const size_t colon = paths.find(':', start);
        const std::string dir = (colon == std::string::npos) ? paths.substr(start) : paths.substr(start, colon - start);
        if (!dir.empty()) {
            const std::string full = dir + "/" + name;
            if (::access(full.c_str(), X_OK) == 0) return true;
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
#endif
    return false;
}
} // namespace

struct AudioPlayer::Impl {
#ifdef TTS_EXPRESSIVE_HAS_ALSA
    snd_pcm_t* alsa_pcm = nullptr;
#endif
    int   pipe_fd   = -1;
    pid_t child_pid = -1;
    bool  ready     = false;
};

AudioPlayer::AudioPlayer() = default;

AudioPlayer::~AudioPlayer() {
    close_immediate();
}

bool AudioPlayer::open(int32_t sample_rate, const std::string& alsa_device) {
    close_immediate();
    if (sample_rate <= 0) return false;

    impl_ = std::make_unique<Impl>();
    sample_rate_ = sample_rate;

#ifdef TTS_EXPRESSIVE_HAS_ALSA
    snd_pcm_t* pcm = nullptr;
    const std::string dev = alsa_device.empty() ? "default" : alsa_device;
    if (snd_pcm_open(&pcm, dev.c_str(), SND_PCM_STREAM_PLAYBACK, 0) >= 0) {
        if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                               1, static_cast<unsigned int>(sample_rate), 1, 80000 /*80ms*/) >= 0) {
            impl_->alsa_pcm = pcm;
            impl_->ready    = true;
            return true;
        }
        snd_pcm_close(pcm);
    }
#else
    (void)alsa_device;
#endif

#if !defined(_WIN32)
    const std::string rate_str = std::to_string(sample_rate);
    const char* argv_aplay[]  = {"aplay", "-q", "-t", "raw", "-f", "S16_LE", "-c", "1", "-r", rate_str.c_str(), "-", nullptr};
    const char* argv_paplay[] = {"paplay", "--raw", "--format=s16le", "--channels=1", nullptr, nullptr};
    std::string pa_rate = "--rate=" + rate_str;
    argv_paplay[4] = pa_rate.c_str();

    const char* const* chosen_argv = nullptr;
    if (executable_exists("paplay"))     chosen_argv = argv_paplay;
    else if (executable_exists("aplay")) chosen_argv = argv_aplay;
    if (!chosen_argv) return false;

    int fds[2]{-1, -1};
    if (::pipe(fds) != 0) return false;

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return false;
    }
    if (pid == 0) {
        ::dup2(fds[0], STDIN_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        const int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        ::execvp(chosen_argv[0], const_cast<char* const*>(chosen_argv));
        ::_exit(127);
    }

    ::close(fds[0]);
    impl_->pipe_fd   = fds[1];
    impl_->child_pid = pid;
    impl_->ready     = true;
    return true;
#else
    return false;
#endif
}

bool AudioPlayer::write(const float* samples, size_t count, const std::atomic<bool>* abort_sig) {
    if (!impl_ || !impl_->ready || !samples || count == 0) return false;

    std::vector<int16_t> pcm(count);
    for (size_t i = 0; i < count; ++i) {
        pcm[i] = static_cast<int16_t>(std::lrintf(std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f));
    }

#ifdef TTS_EXPRESSIVE_HAS_ALSA
    if (impl_->alsa_pcm) {
        size_t offset = 0;
        while (offset < count) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
                snd_pcm_drop(impl_->alsa_pcm);
                return false;
            }
            const size_t chunk = std::min<size_t>(1024, count - offset);
            snd_pcm_sframes_t written = snd_pcm_writei(impl_->alsa_pcm, pcm.data() + offset, chunk);
            if (written < 0) {
                written = snd_pcm_recover(impl_->alsa_pcm, static_cast<int>(written), 1);
                if (written < 0) return false;
            } else {
                offset += static_cast<size_t>(written);
            }
        }
        return true;
    }
#endif

#if !defined(_WIN32)
    if (impl_->pipe_fd >= 0) {
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(pcm.data());
        size_t rem = pcm.size() * sizeof(int16_t);
        size_t off = 0;
        while (rem > 0) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) return false;
            const ssize_t w = ::write(impl_->pipe_fd, bytes + off, std::min<size_t>(rem, 4096));
            if (w <= 0) return false;
            off += static_cast<size_t>(w);
            rem -= static_cast<size_t>(w);
        }
        return true;
    }
#endif
    return false;
}

void AudioPlayer::drain() {
    if (!impl_ || !impl_->ready) return;
#ifdef TTS_EXPRESSIVE_HAS_ALSA
    if (impl_->alsa_pcm) {
        snd_pcm_drain(impl_->alsa_pcm);
        snd_pcm_close(impl_->alsa_pcm);
        impl_->alsa_pcm = nullptr;
    }
#endif
#if !defined(_WIN32)
    if (impl_->pipe_fd >= 0) {
        ::close(impl_->pipe_fd);
        impl_->pipe_fd = -1;
    }
    if (impl_->child_pid > 0) {
        int status = 0;
        ::waitpid(impl_->child_pid, &status, 0);
        impl_->child_pid = -1;
    }
#endif
    impl_->ready = false;
}

void AudioPlayer::close_immediate() {
    if (!impl_) return;
#ifdef TTS_EXPRESSIVE_HAS_ALSA
    if (impl_->alsa_pcm) {
        snd_pcm_drop(impl_->alsa_pcm);
        snd_pcm_close(impl_->alsa_pcm);
        impl_->alsa_pcm = nullptr;
    }
#endif
#if !defined(_WIN32)
    if (impl_->pipe_fd >= 0) {
        ::close(impl_->pipe_fd);
        impl_->pipe_fd = -1;
    }
    if (impl_->child_pid > 0) {
        ::kill(impl_->child_pid, SIGTERM);
        int status = 0;
        ::waitpid(impl_->child_pid, &status, 0);
        impl_->child_pid = -1;
    }
#endif
    impl_->ready = false;
    impl_.reset();
}

bool AudioPlayer::is_open() const {
    return impl_ && impl_->ready;
}

} // namespace simulacrum::tts
