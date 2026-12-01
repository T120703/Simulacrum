#include "config/config_hierarchy.hpp"
#include "config/model_resolver.hpp"
#include "common/jmin.hpp"
#include <filesystem>
#include <iostream>
#include <cmath>

namespace agent::config {

using namespace agent::common::jmin;

// =========================================================================
// PUBLIC API
// =========================================================================
bool ConfigHierarchy::load_from_directory(const std::string& config_root) {
    namespace fs = std::filesystem;
    if (!fs::exists(config_root)) {
        std::cerr << "[ConfigHierarchy] Config root tidak ditemukan: " << config_root << "\n";
        return false;
    }

    // Level 1: Global config (OPSIONAL - pakai default jika tidak ada)
    std::string global_path = (fs::path(config_root) / "global.json").string();
    if (fs::exists(global_path)) {
        load_global(global_path);
    } else {
        std::cout << "[ConfigHierarchy] global.json tidak ditemukan, menggunakan default.\n";
    }

    // Level 2: Runtime config (OPSIONAL)
    std::string runtime_path = (fs::path(config_root) / "runtime.json").string();
    if (fs::exists(runtime_path)) {
        load_runtime(runtime_path);
    }

    // Level 3: Role folders
    size_t role_count = 0;
    for (const auto& entry : fs::directory_iterator(config_root)) {
        if (entry.is_directory()) {
            if (load_role_folder(entry.path().string())) {
                role_count++;
            }
        }
    }

    std::cout << "[ConfigHierarchy] Loaded " << role_count << " role(s) dari " << config_root << "\n";
    return true;
}

const RoleProfile& ConfigHierarchy::role(const std::string& name) const {
    return roles_.at(name);
}

bool ConfigHierarchy::has_role(const std::string& name) const {
    return roles_.find(name) != roles_.end();
}

std::vector<std::string> ConfigHierarchy::list_roles() const {
    std::vector<std::string> out;
    out.reserve(roles_.size());
    for (const auto& [name, _] : roles_) out.push_back(name);
    return out;
}

// =========================================================================
// STEP 1: LOAD GLOBAL (Level 1)
// =========================================================================
bool ConfigHierarchy::load_global(const std::string& path) {
    std::string json = read_file_to_string(path);
    if (json.empty()) return false;

    // General
    global_.max_active_roles = get_int(json, "max_active_roles", static_cast<int>(global_.max_active_roles));
    global_.models_dir       = get_string(json, "models_dir", global_.models_dir);
    global_.config_dir       = get_string(json, "config_dir", global_.config_dir);
    global_.cache_dir        = get_string(json, "cache_dir",  global_.cache_dir);

    // Backend
    if (auto obj = get_raw_object(json, "backend"); !obj.empty()) {
        global_.backend.backend_plugins_path = get_string(obj, "backend_plugins_path", global_.backend.backend_plugins_path);
        global_.backend.enable_npu           = get_bool(obj, "enable_npu", global_.backend.enable_npu);
        global_.backend.verbose_logging      = get_bool(obj, "verbose_logging", global_.backend.verbose_logging);
    }

    // Model defaults
    if (auto obj = get_raw_object(json, "model"); !obj.empty()) {
        merge_model_config(global_.model_defaults, parse_model_config(obj));
    }

    // Context defaults
    if (auto obj = get_raw_object(json, "context"); !obj.empty()) {
        merge_context_config(global_.context_defaults, parse_context_config(obj));
    }

    // Sampler defaults
    if (auto obj = get_raw_object(json, "sampler"); !obj.empty()) {
        merge_sampler_config(global_.sampler_defaults, parse_sampler_config(obj));
    }

    // Generation defaults
    if (auto obj = get_raw_object(json, "generation"); !obj.empty()) {
        merge_generation_config(global_.generation_defaults, parse_generation_config(obj));
    }

    // Chat template defaults
    if (auto obj = get_raw_object(json, "chat_template"); !obj.empty()) {
        merge_chat_template_config(global_.chat_tmpl_defaults, parse_chat_template_config(obj));
    }

    // Cache
    if (auto obj = get_raw_object(json, "cache"); !obj.empty()) {
        global_.cache = parse_cache_config(obj);
    }
    // Fallback ke cache_dir umum
    if (global_.cache.default_cache_dir.empty()) {
        global_.cache.default_cache_dir = global_.cache_dir;
    }

    // Sandbox
    if (auto obj = get_raw_object(json, "sandbox"); !obj.empty()) {
        global_.sandbox.enabled       = get_bool(obj, "enabled", global_.sandbox.enabled);
        global_.sandbox.workspace     = get_string(obj, "workspace", global_.sandbox.workspace);
        global_.sandbox.shell_allowed = get_string_array(obj, "shell_allowed");
        global_.sandbox.read_denied   = get_string_array(obj, "read_denied");
        global_.sandbox.write_paths   = get_string_array(obj, "write_paths");
    }

    // Telemetry
    if (auto obj = get_raw_object(json, "telemetry"); !obj.empty()) {
        global_.telemetry.enabled   = get_bool(obj, "enabled", global_.telemetry.enabled);
        global_.telemetry.dir       = get_string(obj, "dir", global_.telemetry.dir);
        global_.telemetry.level     = get_string(obj, "level", global_.telemetry.level);
        global_.telemetry.retention = get_int(obj, "retention", global_.telemetry.retention);
    }

    std::cout << "[ConfigHierarchy] global.json loaded.\n";
    return true;
}

// =========================================================================
// STEP 2: LOAD RUNTIME (Level 2)
// =========================================================================
bool ConfigHierarchy::load_runtime(const std::string& path) {
    std::string json = read_file_to_string(path);
    if (json.empty()) return false;

    // Runtime.json hanya override field runtime (backend, model, context, sampler, generation, chat_template)
    if (auto obj = get_raw_object(json, "backend"); !obj.empty()) {
        global_.backend.backend_plugins_path = get_string(obj, "backend_plugins_path", global_.backend.backend_plugins_path);
        global_.backend.enable_npu           = get_bool(obj, "enable_npu", global_.backend.enable_npu);
        global_.backend.verbose_logging      = get_bool(obj, "verbose_logging", global_.backend.verbose_logging);
    }
    if (auto obj = get_raw_object(json, "model"); !obj.empty()) {
        merge_model_config(global_.model_defaults, parse_model_config(obj));
    }
    if (auto obj = get_raw_object(json, "context"); !obj.empty()) {
        merge_context_config(global_.context_defaults, parse_context_config(obj));
    }
    if (auto obj = get_raw_object(json, "sampler"); !obj.empty()) {
        merge_sampler_config(global_.sampler_defaults, parse_sampler_config(obj));
    }
    if (auto obj = get_raw_object(json, "generation"); !obj.empty()) {
        merge_generation_config(global_.generation_defaults, parse_generation_config(obj));
    }
    if (auto obj = get_raw_object(json, "chat_template"); !obj.empty()) {
        merge_chat_template_config(global_.chat_tmpl_defaults, parse_chat_template_config(obj));
    }

    std::cout << "[ConfigHierarchy] runtime.json loaded (override applied).\n";
    return true;
}

// =========================================================================
// STEP 3: LOAD ROLE FOLDER (Level 3)
// =========================================================================
bool ConfigHierarchy::load_role_folder(const std::string& role_dir) {
    namespace fs = std::filesystem;
    fs::path dir_path(role_dir);
    std::string role_name = dir_path.filename().string();

    std::string models_file  = (dir_path / "models.json").string();
    std::string prompts_file = (dir_path / "prompts.json").string();

    if (!fs::exists(models_file)) return false;

    std::string json = read_file_to_string(models_file);
    if (json.empty()) return false;

    RoleProfile profile;
    profile.role_name   = role_name;
    profile.folder_path = role_dir;

    auto& mf = profile.manifest;

    // =========================================================================
    // INHERIT DARI GLOBAL DEFAULTS DULU (Level 1+2)
    // =========================================================================
    mf.name            = role_name;
    mf.model_cfg       = global_.model_defaults;
    mf.ctx_cfg         = global_.context_defaults;
    mf.smp_cfg         = global_.sampler_defaults;
    mf.gen_cfg         = global_.generation_defaults;
    mf.chat_tmpl_cfg   = global_.chat_tmpl_defaults;

    // =========================================================================
    // OVERRIDE DENGAN FIELD DARI ROLE (Level 3)
    // =========================================================================
    mf.name = get_string(json, "name", role_name);

    // Model path (special handling via ModelResolver)
    std::string raw_path = get_string(json, "model_path", "");
    if (!raw_path.empty()) {
        mf.model_cfg.model_path = ModelResolver::resolve(raw_path, global_.models_dir);
    }

    // Load mode (top-level string untuk backward compatibility)
    std::string mode_str = get_string(json, "load_mode", "");
    if (!mode_str.empty()) {
        if (mode_str == "mmap")       mf.model_cfg.load_mode = runtime::ModelLoadMode::Mmap;
        else if (mode_str == "none")  mf.model_cfg.load_mode = runtime::ModelLoadMode::None;
        else if (mode_str == "mlock") mf.model_cfg.load_mode = runtime::ModelLoadMode::Mlock;
        else if (mode_str == "auto")  mf.model_cfg.load_mode = runtime::ModelLoadMode::Auto;
    }

    // Sub-objects override
    if (auto obj = get_raw_object(json, "model"); !obj.empty()) {
        merge_model_config(mf.model_cfg, parse_model_config(obj));
    }
    if (auto obj = get_raw_object(json, "context"); !obj.empty()) {
        merge_context_config(mf.ctx_cfg, parse_context_config(obj));
    }
    if (auto obj = get_raw_object(json, "sampling"); !obj.empty()) {
        merge_sampler_config(mf.smp_cfg, parse_sampler_config(obj));
    }
    if (auto obj = get_raw_object(json, "generation"); !obj.empty()) {
        merge_generation_config(mf.gen_cfg, parse_generation_config(obj));
    }
    if (auto obj = get_raw_object(json, "chat_template"); !obj.empty()) {
        merge_chat_template_config(mf.chat_tmpl_cfg, parse_chat_template_config(obj));
    }

    // Lazy flag
    mf.is_lazy = get_bool(json, "lazy", true);

    // Prompts
    if (fs::exists(prompts_file)) {
        std::string prompt_json = read_file_to_string(prompts_file);
        profile.prompts.entries = parse_string_map(prompt_json);
    }

    roles_[role_name] = std::move(profile);
    std::cout << "[ConfigHierarchy] Role [" << role_name << "] loaded.\n";
    return true;
}

// =========================================================================
// PARSING HELPERS
// =========================================================================
runtime::ModelConfig ConfigHierarchy::parse_model_config(const std::string& json) {
    runtime::ModelConfig cfg;
    // Sentinel: gunakan nilai "tidak valid" untuk deteksi "tidak di-set"
    cfg.model_path      = get_string(json, "model_path", "");
    cfg.n_gpu_layers    = get_int(json, "n_gpu_layers", -9999);
    cfg.main_gpu        = get_int(json, "main_gpu", -9999);
    cfg.check_tensors   = get_bool(json, "check_tensors", false);
    cfg.use_extra_bufts = get_bool(json, "use_extra_bufts", false);
    cfg.vocab_only      = get_bool(json, "vocab_only", false);
    cfg.no_host         = get_bool(json, "no_host", false);
    cfg.no_alloc        = get_bool(json, "no_alloc", false);
    cfg.load_mtp        = get_bool(json, "load_mtp", false);

    std::string mode_str = get_string(json, "load_mode", "");
    if (mode_str == "auto")       cfg.load_mode = runtime::ModelLoadMode::Auto;
    else if (mode_str == "none")  cfg.load_mode = runtime::ModelLoadMode::None;
    else if (mode_str == "mmap")  cfg.load_mode = runtime::ModelLoadMode::Mmap;
    else if (mode_str == "mlock") cfg.load_mode = runtime::ModelLoadMode::Mlock;
    else if (mode_str == "mmap_mlock") cfg.load_mode = runtime::ModelLoadMode::MmapMlock;
    else if (mode_str == "direct_io")  cfg.load_mode = runtime::ModelLoadMode::DirectIO;
    else cfg.load_mode = runtime::ModelLoadMode::Auto; // sentinel

    std::string split_str = get_string(json, "split_mode", "");
    if (split_str == "none")        cfg.split_mode = runtime::SplitMode::None;
    else if (split_str == "layer")  cfg.split_mode = runtime::SplitMode::Layer;
    else if (split_str == "row")    cfg.split_mode = runtime::SplitMode::Row;
    else if (split_str == "tensor") cfg.split_mode = runtime::SplitMode::Tensor;
    else cfg.split_mode = runtime::SplitMode::None; // sentinel

    std::string lazy_str = get_string(json, "lazy_mode", "");
    if (lazy_str == "off")       cfg.lazy_mode = runtime::LazyMode::Off;
    else if (lazy_str == "auto") cfg.lazy_mode = runtime::LazyMode::Auto;
    else if (lazy_str == "on")   cfg.lazy_mode = runtime::LazyMode::On;
    else cfg.lazy_mode = runtime::LazyMode::Auto; // sentinel

    return cfg;
}

runtime::ContextConfig ConfigHierarchy::parse_context_config(const std::string& json) {
    runtime::ContextConfig cfg;
    cfg.n_ctx           = get_int(json, "n_ctx", 0);
    cfg.n_batch         = get_int(json, "n_batch", 0);
    cfg.n_ubatch        = get_int(json, "n_ubatch", 0);
    cfg.n_seq_max       = get_int(json, "n_seq_max", 0);
    cfg.n_threads       = get_int(json, "n_threads", 0);
    cfg.n_threads_batch = get_int(json, "n_threads_batch", 0);
    cfg.embeddings      = get_bool(json, "embeddings", false);
    cfg.offload_kqv     = get_bool(json, "offload_kqv", false);
    cfg.op_offload      = get_bool(json, "op_offload", false);
    cfg.swa_full        = get_bool(json, "swa_full", false);
    cfg.kv_unified      = get_bool(json, "kv_unified", false);
    cfg.no_perf         = get_bool(json, "no_perf", false);

    // Flash attention (string atau bool)
    std::string fa_str = get_string(json, "flash_attn", "");
    if (fa_str == "auto")         cfg.flash_attn_type = runtime::FlashAttnType::Auto;
    else if (fa_str == "enabled") cfg.flash_attn_type = runtime::FlashAttnType::Enabled;
    else if (fa_str == "disabled") cfg.flash_attn_type = runtime::FlashAttnType::Disabled;

    // Attention type
    std::string attn_str = get_string(json, "attention_type", "");
    if (attn_str == "causal")      cfg.attention_type = runtime::AttentionType::Causal;
    else if (attn_str == "non_causal") cfg.attention_type = runtime::AttentionType::NonCausal;

    // Pooling type
    std::string pool_str = get_string(json, "pooling_type", "");
    if (pool_str == "none")       cfg.pooling_type = runtime::PoolingType::None;
    else if (pool_str == "mean")  cfg.pooling_type = runtime::PoolingType::Mean;
    else if (pool_str == "cls")   cfg.pooling_type = runtime::PoolingType::Cls;
    else if (pool_str == "last")  cfg.pooling_type = runtime::PoolingType::Last;
    else if (pool_str == "rank")  cfg.pooling_type = runtime::PoolingType::Rank;

    // RoPE scaling
    std::string rope_str = get_string(json, "rope_scaling_type", "");
    if (rope_str == "none")      cfg.rope_scaling_type = runtime::RopeScalingType::None;
    else if (rope_str == "linear")    cfg.rope_scaling_type = runtime::RopeScalingType::Linear;
    else if (rope_str == "yarn")      cfg.rope_scaling_type = runtime::RopeScalingType::Yarn;
    else if (rope_str == "longrope")  cfg.rope_scaling_type = runtime::RopeScalingType::Longrope;

    cfg.rope_freq_base  = get_float(json, "rope_freq_base",  NAN);
    cfg.rope_freq_scale = get_float(json, "rope_freq_scale", NAN);

    // YaRN
    cfg.yarn_ext_factor  = get_float(json, "yarn_ext_factor",  NAN);
    cfg.yarn_attn_factor = get_float(json, "yarn_attn_factor", NAN);
    cfg.yarn_beta_fast   = get_float(json, "yarn_beta_fast",   NAN);
    cfg.yarn_beta_slow   = get_float(json, "yarn_beta_slow",   NAN);
    cfg.yarn_orig_ctx    = get_int(json, "yarn_orig_ctx", -1);

    // KV Cache Quantization (string: "f16", "q8_0", "q4_0", dll)
    std::string tk = get_string(json, "type_k", "");
    std::string tv = get_string(json, "type_v", "");
    auto parse_ggml_type = [](const std::string& s) -> int {
        if (s == "f16")  return 1;
        if (s == "q8_0") return 8;
        if (s == "q4_0") return 2;
        if (s == "q4_1") return 3;
        if (s == "q5_0") return 6;
        if (s == "q5_1") return 7;
        if (s == "q6_k") return 14;
        return -1;
    };
    cfg.type_k = parse_ggml_type(tk);
    cfg.type_v = parse_ggml_type(tv);

    cfg.moe_cache_size = get_int(json, "moe_cache_size", -1);
    cfg.defrag_thold   = get_float(json, "defrag_thold", NAN);

    return cfg;
}

runtime::SamplerConfig ConfigHierarchy::parse_sampler_config(const std::string& json) {
    runtime::SamplerConfig cfg;

    // Mode
    std::string mode_str = get_string(json, "mode", "");
    if (mode_str == "standard")    cfg.mode = runtime::SamplerConfig::Mode::Standard;
    else if (mode_str == "greedy") cfg.mode = runtime::SamplerConfig::Mode::Greedy;
    else if (mode_str == "mirostat_v2") cfg.mode = runtime::SamplerConfig::Mode::MirostatV2;
    else if (mode_str == "dry")    cfg.mode = runtime::SamplerConfig::Mode::Dry;

    // Standard samplers (NaN sebagai sentinel)
    cfg.temperature    = get_float(json, "temperature", NAN);
    cfg.top_p          = get_float(json, "top_p", NAN);
    cfg.min_p          = get_float(json, "min_p", NAN);
    cfg.top_k          = get_int(json, "top_k", 0);

    // Penalties
    cfg.penalty_last_n  = get_int(json, "penalty_last_n", 0);
    cfg.penalty_repeat  = get_float(json, "penalty_repeat", NAN);
    cfg.penalty_freq    = get_float(json, "penalty_freq", NAN);
    cfg.penalty_present = get_float(json, "penalty_present", NAN);

    // Mirostat
    cfg.mirostat_tau   = get_float(json, "mirostat_tau", NAN);
    cfg.mirostat_eta   = get_float(json, "mirostat_eta", NAN);

    // DRY
    cfg.dry_multiplier     = get_float(json, "dry_multiplier", NAN);
    cfg.dry_base           = get_float(json, "dry_base", NAN);
    cfg.dry_allowed_length = get_int(json, "dry_allowed_length", 0);
    cfg.dry_penalty_last_n = get_int(json, "dry_penalty_last_n", -9999);

    // General
    cfg.seed              = get_int(json, "seed", -1);
    cfg.banned_token_bias = get_float(json, "banned_token_bias", NAN);

    return cfg;
}

runtime::GenerationConfig ConfigHierarchy::parse_generation_config(const std::string& json) {
    runtime::GenerationConfig cfg;
    cfg.grace_tokens            = get_int(json, "grace_tokens", 0);
    cfg.max_token_repeat_streak = get_int(json, "max_token_repeat_streak", 0);
    return cfg;
}

runtime::ChatTemplateConfig ConfigHierarchy::parse_chat_template_config(const std::string& json) {
    runtime::ChatTemplateConfig cfg;
    cfg.enable_thinking  = get_bool(json, "enable_thinking", false);
    cfg.reasoning_format = get_string(json, "reasoning_format", "");
    return cfg;
}

cache::CacheConfig ConfigHierarchy::parse_cache_config(const std::string& json) {
    cache::CacheConfig cfg;
    int max_str = get_int(json, "max_string_length", 0);
    if (max_str > 0) cfg.max_string_length = static_cast<size_t>(max_str);

    int max_state = get_int(json, "max_state_bytes", 0);
    if (max_state > 0) cfg.max_state_bytes = static_cast<size_t>(max_state);

    cfg.default_cache_dir = get_string(json, "default_cache_dir", "");
    return cfg;
}

// =========================================================================
// MERGE HELPERS
// =========================================================================
// Prinsip: Hanya override field yang EKSPLISIT di-set di `src`.
// Sentinel values:
//   - int: 0 atau -1 (tergantung semantic field)
//   - float: NaN
//   - string: empty
//   - enum: Auto / Unspecified
// =========================================================================

void ConfigHierarchy::merge_model_config(runtime::ModelConfig& dst,
                                         const runtime::ModelConfig& src) {
    if (!src.model_path.empty())        dst.model_path     = src.model_path;
    if (src.n_gpu_layers != -9999)      dst.n_gpu_layers   = src.n_gpu_layers;
    if (src.main_gpu != -9999)          dst.main_gpu       = src.main_gpu;
    if (src.load_mode != runtime::ModelLoadMode::Auto) dst.load_mode = src.load_mode;
    if (src.split_mode != runtime::SplitMode::None) dst.split_mode = src.split_mode;
    if (src.lazy_mode != runtime::LazyMode::Auto) dst.lazy_mode = src.lazy_mode;
    // Bool: gunakan XOR trick - hanya override jika src true (karena default false)
    // Untuk kasus "explicitly set to false", perlu optional<bool> di masa depan
    if (src.check_tensors)   dst.check_tensors   = true;
    if (src.use_extra_bufts) dst.use_extra_bufts = true;
    if (src.vocab_only)      dst.vocab_only      = true;
    if (src.no_host)         dst.no_host         = true;
    if (src.no_alloc)        dst.no_alloc        = true;
    if (src.load_mtp)        dst.load_mtp        = true;
    if (!src.tensor_split.empty()) dst.tensor_split = src.tensor_split;
}

void ConfigHierarchy::merge_context_config(runtime::ContextConfig& dst,
                                           const runtime::ContextConfig& src) {
    if (src.n_ctx != 0)           dst.n_ctx           = src.n_ctx;
    if (src.n_batch != 0)         dst.n_batch         = src.n_batch;
    if (src.n_ubatch != 0)        dst.n_ubatch        = src.n_ubatch;
    if (src.n_seq_max != 0)       dst.n_seq_max       = src.n_seq_max;
    if (src.n_threads != 0)       dst.n_threads       = src.n_threads;
    if (src.n_threads_batch != 0) dst.n_threads_batch = src.n_threads_batch;

    // Float dengan NaN sentinel
    auto merge_float = [](float& d, float s) { if (!std::isnan(s)) d = s; };
    merge_float(dst.rope_freq_base,  src.rope_freq_base);
    merge_float(dst.rope_freq_scale, src.rope_freq_scale);
    merge_float(dst.yarn_ext_factor, src.yarn_ext_factor);
    merge_float(dst.yarn_attn_factor, src.yarn_attn_factor);
    merge_float(dst.yarn_beta_fast,  src.yarn_beta_fast);
    merge_float(dst.yarn_beta_slow,  src.yarn_beta_slow);
    merge_float(dst.defrag_thold,    src.defrag_thold);

    if (src.yarn_orig_ctx != static_cast<uint32_t>(-1)) dst.yarn_orig_ctx = src.yarn_orig_ctx;
    if (src.moe_cache_size != static_cast<size_t>(-1))  dst.moe_cache_size = src.moe_cache_size;

    // Enum dengan Unspecified/Auto sentinel
    if (src.flash_attn_type   != runtime::FlashAttnType::Auto)       dst.flash_attn_type   = src.flash_attn_type;
    if (src.attention_type    != runtime::AttentionType::Unspecified) dst.attention_type    = src.attention_type;
    if (src.pooling_type      != runtime::PoolingType::Unspecified)   dst.pooling_type      = src.pooling_type;
    if (src.rope_scaling_type != runtime::RopeScalingType::Unspecified) dst.rope_scaling_type = src.rope_scaling_type;

    // Bool: default false, jadi hanya override jika true
    if (src.embeddings)  dst.embeddings  = true;
    if (src.offload_kqv) dst.offload_kqv = true;
    if (src.op_offload)  dst.op_offload  = true;
    if (src.swa_full)    dst.swa_full    = true;
    if (src.type_k != -1) dst.type_k = src.type_k;
    if (src.type_v != -1) dst.type_v = src.type_v;
    if (src.kv_unified)  dst.kv_unified  = true;
    if (src.no_perf)     dst.no_perf     = true;
}

void ConfigHierarchy::merge_sampler_config(runtime::SamplerConfig& dst,
                                           const runtime::SamplerConfig& src) {
    // Mode: Standard adalah default, jadi override jika bukan Standard
    if (src.mode != runtime::SamplerConfig::Mode::Standard) dst.mode = src.mode;

    // Float dengan NaN sentinel
    auto merge_float = [](float& d, float s) { if (!std::isnan(s)) d = s; };
    merge_float(dst.temperature,    src.temperature);
    merge_float(dst.top_p,          src.top_p);
    merge_float(dst.min_p,          src.min_p);
    merge_float(dst.penalty_repeat, src.penalty_repeat);
    merge_float(dst.penalty_freq,   src.penalty_freq);
    merge_float(dst.penalty_present, src.penalty_present);
    merge_float(dst.mirostat_tau,   src.mirostat_tau);
    merge_float(dst.mirostat_eta,   src.mirostat_eta);
    merge_float(dst.dry_multiplier, src.dry_multiplier);
    merge_float(dst.dry_base,       src.dry_base);
    merge_float(dst.banned_token_bias, src.banned_token_bias);

    // Int dengan 0 sentinel (atau -9999 untuk dry_penalty_last_n)
    if (src.top_k != 0)                             dst.top_k          = src.top_k;
    if (src.penalty_last_n != 0)                    dst.penalty_last_n = src.penalty_last_n;
    if (src.dry_allowed_length != 0)                dst.dry_allowed_length = src.dry_allowed_length;
    if (src.dry_penalty_last_n != -9999)            dst.dry_penalty_last_n = src.dry_penalty_last_n;
    if (src.seed != static_cast<uint32_t>(-1))      dst.seed           = src.seed;
}

void ConfigHierarchy::merge_generation_config(runtime::GenerationConfig& dst,
                                              const runtime::GenerationConfig& src) {
    if (src.grace_tokens != 0)            dst.grace_tokens            = src.grace_tokens;
    if (src.max_token_repeat_streak != 0) dst.max_token_repeat_streak = src.max_token_repeat_streak;
}

void ConfigHierarchy::merge_chat_template_config(runtime::ChatTemplateConfig& dst,
                                                 const runtime::ChatTemplateConfig& src) {
    if (src.enable_thinking) dst.enable_thinking = true;
    if (!src.reasoning_format.empty()) dst.reasoning_format = src.reasoning_format;
}

} // namespace agent::config