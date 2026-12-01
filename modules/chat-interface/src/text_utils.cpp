#include "chat-interface/text_utils.hpp"
#include <algorithm>
#include <cstdint>

namespace simulacrum::ui::text {

namespace {

// Decode satu codepoint UTF-8 mulai di s[pos]; kembalikan panjang byte (>= 1).
size_t decode_utf8_cp(const std::string& s, size_t pos, uint32_t& cp) {
    const unsigned char c0 = static_cast<unsigned char>(s[pos]);
    if (c0 < 0x80) {
        cp = c0;
        return 1;
    }
    if ((c0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
        cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[pos + 1]) & 0x3Fu);
        return 2;
    }
    if ((c0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
        cp = ((c0 & 0x0Fu) << 12) |
             ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(s[pos + 2]) & 0x3Fu);
        return 3;
    }
    if ((c0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
        cp = ((c0 & 0x07u) << 18) |
             ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12) |
             ((static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(s[pos + 3]) & 0x3Fu);
        return 4;
    }
    cp = c0;
    return 1;
}

// Perkiraan lebar kolom codepoint (East Asian Wide & Emoji = 2, combining = 0, lainnya = 1)
int codepoint_width(uint32_t cp) {
    if (cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;
    // Combining diacritical marks
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0xFE00 && cp <= 0xFE0F)) return 0;
    // CJK / Fullwidth / Emoji umum
    if ((cp >= 0x1100 && cp <= 0x115F) ||
        (cp >= 0x2E80 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0x1F300 && cp <= 0x1FAFF)) {
        return 2;
    }
    return 1;
}

void wrap_paragraph(const std::string& para, int width, std::vector<std::string>& out) {
    if (para.empty()) {
        out.emplace_back("");
        return;
    }

    std::string line;
    int line_w = 0;

    auto flush_line = [&]() {
        out.push_back(std::move(line));
        line.clear();
        line_w = 0;
    };

    size_t i = 0;
    const size_t n = para.size();
    while (i < n) {
        // Lewati spasi di awal baris baru, pertahankan spasi tunggal antar kata
        if (para[i] == ' ' || para[i] == '\t') {
            while (i < n && (para[i] == ' ' || para[i] == '\t')) ++i;
            if (i >= n) break;
            if (!line.empty()) {
                if (line_w + 1 <= width) {
                    line.push_back(' ');
                    ++line_w;
                } else {
                    flush_line();
                }
            }
            continue;
        }

        // Ambil satu kata penuh
        size_t word_start = i;
        while (i < n && para[i] != ' ' && para[i] != '\t') ++i;
        std::string word = para.substr(word_start, i - word_start);
        int word_w = utf8_display_width(word);

        if (word_w <= width) {
            if (line_w + word_w > width && !line.empty()) {
                if (!line.empty() && line.back() == ' ') line.pop_back();
                flush_line();
            }
            line += word;
            line_w += word_w;
        } else {
            // Kata lebih panjang dari width: pecah pada batas codepoint UTF-8
            if (!line.empty()) {
                if (line.back() == ' ') line.pop_back();
                flush_line();
            }
            size_t wp = 0;
            while (wp < word.size()) {
                uint32_t cp = 0;
                size_t len = decode_utf8_cp(word, wp, cp);
                int cw = std::max(1, codepoint_width(cp));
                if (line_w + cw > width && !line.empty()) {
                    flush_line();
                }
                line.append(word, wp, len);
                line_w += cw;
                wp += len;
            }
        }
    }

    if (!line.empty() || out.empty()) {
        if (!line.empty() && line.back() == ' ') line.pop_back();
        out.push_back(std::move(line));
    }
}

} // namespace

std::string strip_ansi(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c != 0x1B) { out.push_back(s[i]); ++i; continue; }
        if (i + 1 >= n) { ++i; break; }
        unsigned char next = static_cast<unsigned char>(s[i + 1]);
        if (next == '[') {
            size_t j = i + 2;
            while (j < n) {
                unsigned char p = static_cast<unsigned char>(s[j]);
                if (p >= 0x30 && p <= 0x3F) { ++j; continue; }
                break;
            }
            while (j < n) {
                unsigned char p = static_cast<unsigned char>(s[j]);
                if (p >= 0x20 && p <= 0x2F) { ++j; continue; }
                break;
            }
            if (j < n) {
                unsigned char f = static_cast<unsigned char>(s[j]);
                if (f >= 0x40 && f <= 0x7E) { i = j + 1; continue; }
            }
            i = (j > i + 2) ? j : i + 2;
            continue;
        }
        if (next == ']' || next == 'P' || next == '_' || next == '^' || next == 'X') {
            size_t j = i + 2;
            while (j < n) {
                unsigned char p = static_cast<unsigned char>(s[j]);
                if (p == 0x07) { ++j; break; }
                if (p == 0x1B && j + 1 < n &&
                    static_cast<unsigned char>(s[j + 1]) == '\\') {
                    j += 2; break;
                }
                ++j;
            }
            i = j;
            continue;
        }
        i += 2;
    }
    return out;
}

std::string wint_to_utf8(wint_t wc) {
    uint32_t cp = static_cast<uint32_t>(wc);
    std::string out;
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

size_t utf8_prev_char_pos(const std::string& s, size_t byte_pos) {
    if (byte_pos == 0 || s.empty()) return 0;
    size_t i = std::min(byte_pos, s.size()) - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    return i;
}

size_t utf8_next_char_pos(const std::string& s, size_t byte_pos) {
    if (byte_pos >= s.size()) return s.size();
    uint32_t cp = 0;
    return std::min(s.size(), byte_pos + decode_utf8_cp(s, byte_pos, cp));
}

void pop_last_utf8_char(std::string& s) {
    if (s.empty()) return;
    s.erase(utf8_prev_char_pos(s, s.size()));
}

int utf8_display_width(const std::string& s) {
    int total = 0;
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = 0;
        size_t len = decode_utf8_cp(s, i, cp);
        total += codepoint_width(cp);
        i += len;
    }
    return total;
}

std::string utf8_truncate_to_width(const std::string& s, int max_width) {
    if (max_width <= 0) return {};
    std::string out;
    out.reserve(s.size());
    int cur = 0;
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = 0;
        size_t len = decode_utf8_cp(s, i, cp);
        int cw = codepoint_width(cp);
        if (cur + cw > max_width) break;
        out.append(s, i, len);
        cur += cw;
        i += len;
    }
    return out;
}

std::vector<std::string> wrap_text(const std::string& text, int width) {
    if (width <= 0) width = 1;
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) {
            wrap_paragraph(text.substr(start), width, lines);
            break;
        }
        wrap_paragraph(text.substr(start, nl - start), width, lines);
        start = nl + 1;
    }
    if (lines.empty()) lines.emplace_back("");
    return lines;
}

} // namespace simulacrum::ui::text
