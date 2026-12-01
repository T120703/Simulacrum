#pragma once

/**
 * =============================================================================
 * Llama Agent - Runtime Domain Umbrella Header
 * =============================================================================
 * Modul ini mencakup seluruh infrastruktur inferensi tingkat rendah (low-level):
 * 1. Config   : Konfigurasi model, sampling, hardware, dan context window.
 * 2. Backend  : Manajemen driver perangkat keras (CPU A76 & NPU RK3588/Rocket).
 * 3. Sampler  : Rantai pemilihan token (Top-K, Top-P, Min-P, Temp, Repetition).
 * 4. Model    : Representasi bobot GGUF, vocabulary, tokenizer, dan chat templates.
 * 5. Context  : Eksekusi komputasi KV cache, prefill NPU, dan generasi CPU.
 * =============================================================================
 */

// 1. Konfigurasi & Tipe Data Dasar

// 2. Abstraksi Hardware & Driver
#include "runtime/backend.hpp"

// 3. Pipeline Sampling Token
#include "runtime/sampler.hpp"

// 4. Manajemen Bobot Model & Tokenizer
#include "runtime/model.hpp"

// 5. Jendela Eksekusi & KV Cache
#include "runtime/context.hpp"

namespace agent {
    // Mengekspor namespace runtime ke alias jika diperlukan
    namespace rt = ::agent::runtime;
}