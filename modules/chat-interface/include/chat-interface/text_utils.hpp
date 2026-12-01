#pragma once
#include <cstddef>
#include <cwchar>
#include <string>
#include <vector>

namespace simulacrum::ui::text {

// Strip semua ANSI escape sequences dari string
std::string strip_ansi(const std::string& s);

// Konversi wint_t ke UTF-8 string
std::string wint_to_utf8(wint_t wc);

// Navigasi batas karakter UTF-8 (aman untuk multi-byte)
size_t utf8_prev_char_pos(const std::string& s, size_t byte_pos);
size_t utf8_next_char_pos(const std::string& s, size_t byte_pos);

// Hapus 1 karakter UTF-8 terakhir dari string
void pop_last_utf8_char(std::string& s);

// Estimasi jumlah kolom tampilan UTF-8 (independen locale)
int utf8_display_width(const std::string& s);

// Potong string UTF-8 agar lebar tampilannya <= max_width tanpa membelah codepoint
std::string utf8_truncate_to_width(const std::string& s, int max_width);

// Word-wrap text ke lebar kolom tertentu (menjaga '\n', aman UTF-8)
std::vector<std::string> wrap_text(const std::string& text, int width);

} // namespace simulacrum::ui::text
