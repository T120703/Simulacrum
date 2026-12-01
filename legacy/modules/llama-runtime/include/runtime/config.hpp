#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace agent::runtime {

// =========================================================================
// ENUMS (Mirror dari llama.h agar type-safe di C++)
// =========================================================================
enum class ModelLoadMode : int32_t {
    Auto = -1, None = 0, Mmap = 1, Mlock = 2, MmapMlock = 3, DirectIO = 4
};

enum class SplitMode : int32_t {
    None = 0, Layer = 1, Row = 2, Tensor = 3
};

enum class LazyMode : int32_t {
    Off = 0, Auto = 1, On = 2
};

enum class FlashAttnType : int32_t {
    Auto = -1, Disabled = 0, Enabled = 1
};

enum class RopeScalingType : int32_t {
    Unspecified = -1, None = 0, Linear = 1, Yarn = 2, Longrope = 3
};

enum class PoolingType : int32_t {
    Unspecified = -1, None = 0, Mean = 1, Cls = 2, Last = 3, Rank = 4
};

enum class AttentionType : int32_t {
    Unspecified = -1, Causal = 0, NonCausal = 1
};

enum class ContextType : int32_t {
    Default = 0, Mtp = 1
};

// =========================================================================
// DOMAIN: Backend
// =========================================================================
struct BackendConfig {
    std::string backend_plugins_path = "";
    bool        enable_npu           = true;
    bool        verbose_logging      = false;
};

// =========================================================================
// DOMAIN: Model Loading
// =========================================================================
struct ModelConfig {
    std::string   model_path;
    int32_t       n_gpu_layers      = 0;
    ModelLoadMode load_mode         = ModelLoadMode::Auto;
    SplitMode     split_mode        = SplitMode::None;
    LazyMode      lazy_mode         = LazyMode::Auto;
    int32_t       main_gpu          = 0;
    bool          check_tensors     = false;
    bool          use_extra_bufts   = false;   // ← FIX: sebelumnya hardcoded false
    bool          vocab_only        = false;
    bool          no_host           = false;
    bool          no_alloc          = false;
    bool          load_mtp          = false;
    // tensor_split akan di-handle terpisah (vector)
    std::vector<float> tensor_split;
};

// =========================================================================
// DOMAIN: Chat Template (thinking mode / reasoning)
// =========================================================================
struct ChatTemplateConfig {
    bool        enable_thinking   = false;
    std::string reasoning_format  = "deepseek";
};

// =========================================================================
// DOMAIN: Context
// =========================================================================
struct ContextConfig {
    uint32_t        n_ctx               = 4096;
    uint32_t        n_batch             = 512;
    uint32_t        n_ubatch            = 512;
    uint32_t        n_seq_max           = 1;
    int32_t         n_threads           = 4;
    int32_t         n_threads_batch     = 4;
    bool            embeddings          = false;
    bool            offload_kqv         = true;
    bool            op_offload          = true;
    bool            swa_full            = true;
    bool            kv_unified          = true;
    bool            no_perf             = false;

    // Attention & RoPE
    FlashAttnType   flash_attn_type     = FlashAttnType::Auto;
    AttentionType   attention_type      = AttentionType::Unspecified;
    PoolingType     pooling_type        = PoolingType::Unspecified;
    ContextType     ctx_type            = ContextType::Default;
    RopeScalingType rope_scaling_type   = RopeScalingType::Unspecified;
    float           rope_freq_base      = 0.0f;
    float           rope_freq_scale     = 0.0f;

    // YaRN
    float           yarn_ext_factor     = -1.0f;
    float           yarn_attn_factor    = 1.0f;
    float           yarn_beta_fast      = 32.0f;
    float           yarn_beta_slow      = 1.0f;
    uint32_t        yarn_orig_ctx       = 0;

    // KV Cache Quantization (HEMAT RAM!)
    int32_t         type_k              = -1;   // -1 = auto (GGML_TYPE_F16)
    int32_t         type_v              = -1;

    // MoE
    size_t          moe_cache_size      = 0;

    // Defrag
    float           defrag_thold        = -1.0f;

    // Chat template (thinking mode / reasoning)
    ChatTemplateConfig chat_tmpl_cfg;
};

// =========================================================================
// DOMAIN: Sampling
// =========================================================================
struct SamplerConfig {
    // Mode selection
    enum class Mode {
        Standard,   // temp + top_k + top_p + min_p + penalties
        Greedy,     // argmax (deterministic)
        MirostatV2, // adaptive cross-entropy
        Dry         // Don't Repeat Yourself
    } mode = Mode::Standard;

    // Standard samplers
    float    temperature        = 0.6f;
    float    top_p              = 0.95f;
    float    min_p              = 0.0f;
    int32_t  top_k              = 20;

    // Penalties (LENGKAP!) - default AGAK PAKAI (jangan nol / tidak ada)
    // - penalty_repeat  : tambahkan score ke token yang SUDAH muncul (>1.0 = hambat)
    // - penalty_freq    : tambahkan score ke token yang sering muncul (>0 = hambat)
    // - penalty_present : tambahkan score ke token yang sudah muncul (>0 = hambat)
    int32_t  penalty_last_n     = 64;
    float    penalty_repeat     = 1.15f;   // 🚨🚨 DIHAMBATKAN (sebelumnya 1.0 = tidak ada, 1.15 = kuat)
    float    penalty_freq       = 0.35f;   // 🚨🚨 DIHAMBATKAN
    float    penalty_present    = 0.30f;   // 🚨🚨 DIHAMBATKAN

    // Mirostat v2
    float    mirostat_tau       = 5.0f;
    float    mirostat_eta       = 0.1f;

    // DRY
    float    dry_multiplier     = 0.8f;
    float    dry_base           = 1.75f;
    int32_t  dry_allowed_length = 2;
    int32_t  dry_penalty_last_n = -1;

    // General
    uint32_t seed               = 42;
    float    banned_token_bias  = -100.0f;   // ← FIX: generalisasi dari hardcoded
};

// =========================================================================
// DOMAIN: Generation (BARU - pisah dari Context)
// =========================================================================
struct GenerationConfig {
    int32_t grace_tokens            = 100;
    int32_t max_token_repeat_streak = 4;
};

} // namespace agent::runtime