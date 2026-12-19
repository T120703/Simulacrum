#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace simulacrum::machina {

// Buffers partial stop strings and incomplete UTF-8 sequences between chunks.
class StreamBuffer {
public:
    StreamBuffer(const std::vector<std::string>& stop_strings,
                 std::function<void(std::string_view)> on_safe_piece)
        : on_safe_piece_(std::move(on_safe_piece)), stop_strings_(stop_strings) {
        stop_strings_.erase(std::remove_if(stop_strings_.begin(), stop_strings_.end(),
            [](const std::string& value) { return value.empty(); }), stop_strings_.end());
    }

    bool process_piece(std::string_view piece, std::string& full_output,
                       std::string& matched_stop) {
        full_output_ = &full_output;
        if (!piece.empty()) pending_.append(piece.data(), piece.size());

        size_t earliest_pos = std::string::npos;
        size_t earliest_order = std::string::npos;
        for (size_t i = 0; i < stop_strings_.size(); ++i) {
            const size_t pos = pending_.find(stop_strings_[i]);
            if (pos != std::string::npos &&
                (pos < earliest_pos || (pos == earliest_pos && i < earliest_order))) {
                earliest_pos = pos;
                earliest_order = i;
            }
        }
        if (earliest_pos != std::string::npos) {
            matched_stop = stop_strings_[earliest_order];
            emit(std::string_view(pending_).substr(0, earliest_pos), full_output);
            pending_.clear();
            stopped_ = true;
            return true;
        }

        const size_t safe = safe_prefix_len(pending_);
        if (safe > 0) {
            emit(std::string_view(pending_).substr(0, safe), full_output);
            pending_.erase(0, safe);
        }
        return false;
    }

    void flush_remaining() {
        if (stopped_ || pending_.empty() || !full_output_) return;
        const size_t safe = utf8_safe_len(pending_);
        if (safe > 0) {
            emit(std::string_view(pending_).substr(0, safe), *full_output_);
            pending_.erase(0, safe);
        }
    }

private:
    void emit(std::string_view text, std::string& full_output) {
        if (text.empty()) return;
        full_output.append(text.data(), text.size());
        if (on_safe_piece_) on_safe_piece_(text);
    }

    size_t safe_prefix_len(const std::string& value) const noexcept {
        size_t safe = value.size();
        for (const auto& stop : stop_strings_) {
            const size_t max_len = std::min(value.size(), stop.size() - 1);
            for (size_t len = max_len; len > 0; --len) {
                if (value.compare(value.size() - len, len, stop, 0, len) == 0) {
                    safe = std::min(safe, value.size() - len);
                    break;
                }
            }
        }
        return utf8_safe_len(std::string_view(value).substr(0, safe));
    }

    static size_t utf8_safe_len(std::string_view value) noexcept {
        if (value.empty()) return 0;
        size_t lead_pos = value.size() - 1;
        size_t continuation = 0;
        while (lead_pos > 0 && continuation < 3 &&
               (static_cast<unsigned char>(value[lead_pos]) & 0xC0u) == 0x80u) {
            --lead_pos;
            ++continuation;
        }
        const unsigned char lead = static_cast<unsigned char>(value[lead_pos]);
        size_t expected = 1;
        if ((lead & 0xE0u) == 0xC0u) expected = 2;
        else if ((lead & 0xF0u) == 0xE0u) expected = 3;
        else if ((lead & 0xF8u) == 0xF0u) expected = 4;
        else if ((lead & 0x80u) != 0) return value.size();
        const size_t present = value.size() - lead_pos;
        return present < expected ? lead_pos : value.size();
    }

    std::function<void(std::string_view)> on_safe_piece_;
    std::vector<std::string> stop_strings_;
    std::string pending_;
    std::string* full_output_ = nullptr;
    bool stopped_ = false;
};

} // namespace simulacrum::machina