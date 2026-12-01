#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace simulacrum::engine {

class StreamBuffer {
public:
    StreamBuffer(const std::vector<std::string>& stop_strings,
                 std::function<void(const std::string&)> on_token_cb)
        : on_token_cb_(std::move(on_token_cb)) {
        stop_strings_.reserve(stop_strings.size());
        for (const auto& s : stop_strings) {
            if (!s.empty()) stop_strings_.push_back(s);
        }
        for (const auto& s : stop_strings_) {
            if (s.size() > max_stop_len_) max_stop_len_ = s.size();
        }
    }

    bool process_piece(const std::string& piece, std::string& full_output,
                       std::string& matched_stop) {
        full_output_ = &full_output;
        pending_ += piece;

        // 1. Cari stop string yang posisinya paling awal (earliest occurrence)
        size_t earliest_pos = std::string::npos;
        std::string earliest_stop;

        for (const auto& s : stop_strings_) {
            const size_t pos = pending_.find(s);
            if (pos != std::string::npos) {
                if (earliest_pos == std::string::npos || pos < earliest_pos) {
                    earliest_pos = pos;
                    earliest_stop = s;
                }
            }
        }

        if (earliest_pos != std::string::npos) {
            matched_stop = earliest_stop;
            emit(pending_.substr(0, earliest_pos), full_output);
            pending_.clear();
            return true;
        }

        // 2. Pancarkan byte yang pasti aman (bukan kandidat stop string & bukan UTF-8 terpotong)
        const size_t safe_len = safe_prefix_len(pending_);
        if (safe_len > 0) {
            emit(pending_.substr(0, safe_len), full_output);
            pending_.erase(0, safe_len);
        }
        return false;
    }

    void flush_remaining() {
        if (pending_.empty() || full_output_ == nullptr) return;
        emit(pending_, *full_output_);
        pending_.clear();
    }

private:
    void emit(const std::string& text, std::string& full_output) {
        if (text.empty()) return;
        full_output += text;
        if (on_token_cb_) on_token_cb_(text);
    }

    size_t safe_prefix_len(const std::string& s) const {
        size_t safe = s.size();
        for (const auto& stop : stop_strings_) {
            if (stop.empty()) continue;
            const size_t max_len = std::min(s.size(), stop.size() - 1);
            for (size_t len = max_len; len >= 1; --len) {
                if (s.compare(s.size() - len, len, stop, 0, len) == 0) {
                    safe = std::min(safe, s.size() - len);
                    break;
                }
            }
        }
        // Validasi UTF-8 dievaluasi SETELAH pemotongan batas stop string
        // agar tidak memotong di tengah karakter multibyte
        return utf8_safe_len(s.substr(0, safe));
    }

    static size_t utf8_safe_len(const std::string& s) {
        const size_t n = s.size();
        size_t i = n;
        size_t continuation = 0;
        while (i > 0 && continuation < 4) {
            const unsigned char c = static_cast<unsigned char>(s[i - 1]);
            if ((c & 0xC0) != 0x80) break;
            --i;
            ++continuation;
        }
        if (i == 0) return 0;

        const unsigned char lead = static_cast<unsigned char>(s[i - 1]);
        size_t needed = 1;
        if ((lead & 0x80) == 0x00) {
            needed = 1;
        } else if ((lead & 0xE0) == 0xC0) {
            needed = 2;
        } else if ((lead & 0xF0) == 0xE0) {
            needed = 3;
        } else if ((lead & 0xF8) == 0xF0) {
            needed = 4;
        } else {
            return n;
        }

        const size_t have = n - (i - 1);
        return have < needed ? i - 1 : n;
    }

    std::vector<std::string> stop_strings_;
    std::function<void(const std::string&)> on_token_cb_;
    std::string pending_;
    std::string* full_output_ = nullptr;
    size_t max_stop_len_ = 0;
};

} // namespace simulacrum::engine
