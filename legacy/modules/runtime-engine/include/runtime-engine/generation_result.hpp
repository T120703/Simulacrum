#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace simulacrum::engine {

enum class FinishReason {
    Unknown,
    EOG,            // Model selesai secara alami (EOS token)
    Length,         // Terhenti karena batas max_tokens tercapai
    StopString,     // Terhenti karena menemukan salah satu stop_strings
    ContextLimit,   // Konteks KV n_ctx penuh
    Cancelled       // Dibatalkan oleh pengguna / abort signal
};

inline const char* finish_reason_name(FinishReason r) {
    switch (r) {
        case FinishReason::EOG:          return "stop";
        case FinishReason::Length:       return "length";
        case FinishReason::StopString:   return "stop_string";
        case FinishReason::ContextLimit: return "context_limit";
        case FinishReason::Cancelled:    return "cancelled";
        default:                         return "unknown";
    }
}

struct GenerationMetrics {
    int32_t prompt_tokens    = 0;
    double  prompt_time_ms   = 0.0;
    double  prefill_tps      = 0.0;

    int32_t gen_tokens       = 0;
    double  gen_time_ms      = 0.0;
    double  generation_tps   = 0.0;
    double  ttft_ms          = 0.0; // Time-to-First-Token (milidetik)

    double  total_time_ms    = 0.0;

    bool    cache_hit        = false;
    size_t  reused_tokens    = 0;
    double  reuse_time_ms    = 0.0;
    double  reuse_tps        = 0.0;

    size_t  context_size     = 0;
    double  context_usage_percent = 0.0;
};

struct GenerationResult {
    std::string          text;                // Hasil teks utama (bersih)
    std::string          reasoning_text;      // Teks proses penalaran (<think>) jika ada
    FinishReason         finish_reason = FinishReason::Unknown;
    std::string          matched_stop_string; // Stop string spesifik yang memicu terminasi (bila ada)
    std::vector<int32_t> generated_tokens;    // Daftar ID token yang dihasilkan

    GenerationMetrics    metrics;
    bool                 success = false;
    std::string          error_message;
};

} // namespace simulacrum::engine