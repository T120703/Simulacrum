// modules/runtime-engine/src/config/config_loader.cpp
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/stt_types.hpp"
#include "runtime-engine/tts_types.hpp"
#include "json_parser.hpp"

#include <fstream>
#include <cmath>
#include <limits>
#include <iostream>
#include <sstream>

namespace simulacrum::engine {

using namespace json;

static std::string read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open config file: " + path);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (!file.good() && !file.eof()) throw std::runtime_error("cannot read config file: " + path);
    return buffer.str();
}

namespace {
void set_float_exact(const Value::Object& obj, const char* key, const std::string& prefix, float& target) {
    if (const auto* v = find(obj, key)) {
        if (!v->is_number() || !std::isfinite(v->as_number())) {
            throw std::runtime_error("config field '" + prefix + key + "' must be a finite number");
        }
        target = static_cast<float>(v->as_number());
    }
}
void parse_backend(const Value::Object& obj, LlmConfig::Backend& cfg) {
    set_string(obj, "backend_plugins_path", "backend_options.", cfg.plugins_path);
    set_bool(obj, "enable_npu", "backend_options.", cfg.enable_npu);
    set_bool(obj, "verbose_logging", "backend_options.", cfg.verbose_logging);
}
void parse_open_rknpu2(const Value::Object& obj, LlmConfig::OpenRknpu2& cfg) {
    set_unsigned(obj, "context_tokens", "open_rknpu2.", cfg.context_tokens);
    set_unsigned(obj, "prefill_chunk_tokens", "open_rknpu2.", cfg.prefill_chunk_tokens);
    set_unsigned(obj, "prefill_lanes", "open_rknpu2.", cfg.prefill_lanes);
    set_unsigned(obj, "compute_threads", "open_rknpu2.", cfg.compute_threads);
    set_unsigned(obj, "npu_core_mask", "open_rknpu2.", cfg.npu_core_mask);
    set_unsigned(obj, "cpu_affinity_mask", "open_rknpu2.", cfg.cpu_affinity_mask);
    set_bool(obj, "autotune_enabled", "open_rknpu2.", cfg.autotune_enabled);
    set_string(obj, "tuning_cache_path", "open_rknpu2.", cfg.tuning_cache_path);
    set_unsigned(obj, "attention_tile_tokens", "open_rknpu2.", cfg.attention_tile_tokens);

    if (cfg.prefill_chunk_tokens == 0 || cfg.compute_threads == 0)
        throw std::runtime_error("open_rknpu2.prefill_chunk_tokens and compute_threads must be positive");
    if (cfg.prefill_lanes < 1 || cfg.prefill_lanes > 2)
        throw std::runtime_error("open_rknpu2.prefill_lanes must be 1 or 2");
    if (cfg.npu_core_mask == 0 || cfg.npu_core_mask > 7)
        throw std::runtime_error("open_rknpu2.npu_core_mask must select NPU cores in range 1..7");
    if (cfg.attention_tile_tokens == 0)
        throw std::runtime_error("open_rknpu2.attention_tile_tokens must be positive");
}
void parse_model(const Value::Object& obj, LlmConfig::Model& cfg) {
    if (find(obj, "load_mode")) {
        throw std::runtime_error("config field 'model.load_mode' moved to runtime config as 'engine.load_mode'");
    }
    if (find(obj, "lazy_mode")) {
        throw std::runtime_error("config field 'model.lazy_mode' moved to runtime config as 'engine.lazy_mode'");
    }
    set_string(obj, "model_path", "model.", cfg.path);
    if (find(obj, "path")) set_string(obj, "path", "model.", cfg.path);
    set_signed(obj, "n_gpu_layers", "model.", cfg.n_gpu_layers);
    set_bool(obj, "check_tensors", "model.", cfg.check_tensors);
    set_bool(obj, "use_extra_bufts", "model.", cfg.use_extra_bufts);
    set_bool(obj, "vocab_only", "model.", cfg.vocab_only);
    set_bool(obj, "no_host", "model.", cfg.no_host);
    set_bool(obj, "no_alloc", "model.", cfg.no_alloc);
    set_bool(obj, "load_mtp", "model.", cfg.load_mtp);
}
void parse_context(const Value::Object& obj, LlmConfig::Context& cfg) {
    set_unsigned(obj, "n_ctx", "context.", cfg.n_ctx);
    set_unsigned(obj, "n_batch", "context.", cfg.n_batch);
    set_unsigned(obj, "n_ubatch", "context.", cfg.n_ubatch);
    set_signed(obj, "n_threads", "context.", cfg.n_threads);
    set_signed(obj, "n_threads_batch", "context.", cfg.n_threads_batch);
    set_bool(obj, "embeddings", "context.", cfg.embeddings);
    set_bool(obj, "offload_kqv", "context.", cfg.offload_kqv);
    set_bool(obj, "op_offload", "context.", cfg.op_offload);
    set_bool(obj, "swa_full", "context.", cfg.swa_full);
    set_bool(obj, "kv_unified", "context.", cfg.kv_unified);
    set_bool(obj, "no_perf", "context.", cfg.no_perf);
    set_string(obj, "flash_attn", "context.", cfg.flash_attn);
    set_string(obj, "pooling", "context.", cfg.pooling);
    set_signed(obj, "type_k", "context.", cfg.type_k);
    set_signed(obj, "type_v", "context.", cfg.type_v);
    set_string(obj, "ctx_type", "context.", cfg.ctx_type);
    set_string(obj, "rope_scaling_type", "context.", cfg.rope_scaling_type);
    set_string(obj, "attention_type", "context.", cfg.attention_type);
    set_float(obj, "rope_freq_base", "context.", cfg.rope_freq_base);
    set_float(obj, "rope_freq_scale", "context.", cfg.rope_freq_scale);
    set_float(obj, "yarn_ext_factor", "context.", cfg.yarn_ext_factor);
    set_float(obj, "yarn_attn_factor", "context.", cfg.yarn_attn_factor);
    set_float(obj, "yarn_beta_fast", "context.", cfg.yarn_beta_fast);
    set_float(obj, "yarn_beta_slow", "context.", cfg.yarn_beta_slow);
    set_unsigned(obj, "yarn_orig_ctx", "context.", cfg.yarn_orig_ctx);
    set_float(obj, "defrag_thold", "context.", cfg.defrag_thold);
    set_unsigned(obj, "n_seq_max", "context.", cfg.n_seq_max);
    set_unsigned(obj, "n_rs_seq", "context.", cfg.n_rs_seq);
    set_unsigned(obj, "moe_cache_size", "context.", cfg.moe_cache_size);
    if (cfg.flash_attn != "auto" && cfg.flash_attn != "enabled" && cfg.flash_attn != "disabled")
        throw std::runtime_error("context.flash_attn must be auto, enabled, or disabled");
    if (cfg.pooling != "unspecified" && cfg.pooling != "none" && cfg.pooling != "mean" &&
        cfg.pooling != "cls" && cfg.pooling != "last" && cfg.pooling != "rank")
        throw std::runtime_error("context.pooling has an unsupported value");
    if (cfg.ctx_type != "default" && cfg.ctx_type != "mtp")
        throw std::runtime_error("context.ctx_type must be default or mtp");
    if (cfg.rope_scaling_type != "unspecified" && cfg.rope_scaling_type != "none" &&
        cfg.rope_scaling_type != "linear" && cfg.rope_scaling_type != "yarn" &&
        cfg.rope_scaling_type != "longrope")
        throw std::runtime_error("context.rope_scaling_type has an unsupported value");
    if (cfg.attention_type != "unspecified" && cfg.attention_type != "causal" &&
        cfg.attention_type != "non_causal")
        throw std::runtime_error("context.attention_type must be unspecified, causal, or non_causal");
    if (!std::isfinite(cfg.rope_freq_base) || !std::isfinite(cfg.rope_freq_scale) ||
        !std::isfinite(cfg.yarn_ext_factor) || !std::isfinite(cfg.yarn_attn_factor) ||
        !std::isfinite(cfg.yarn_beta_fast) || !std::isfinite(cfg.yarn_beta_slow) ||
        !std::isfinite(cfg.defrag_thold) || cfg.n_seq_max == 0)
        throw std::runtime_error("context advanced options contain invalid values");
    if (section(obj, "chat_template")) {
        throw std::runtime_error("chat_template must be configured at the LLM config root");
    }
}
void parse_sampler(const Value::Object& obj, LlmConfig::Sampler& cfg) {
    set_string(obj, "mode", "sampler.", cfg.mode);
    set_float(obj, "temperature", "sampler.", cfg.temperature);
    set_float(obj, "top_p", "sampler.", cfg.top_p);
    set_float(obj, "min_p", "sampler.", cfg.min_p);
    set_signed(obj, "top_k", "sampler.", cfg.top_k);
    set_signed(obj, "penalty_last_n", "sampler.", cfg.penalty_last_n);
    set_float(obj, "penalty_repeat", "sampler.", cfg.penalty_repeat);
    set_float(obj, "penalty_freq", "sampler.", cfg.penalty_freq);
    set_float(obj, "penalty_present", "sampler.", cfg.penalty_present);
    set_unsigned(obj, "seed", "sampler.", cfg.seed);
    set_float(obj, "mirostat_tau", "sampler.", cfg.mirostat_tau);
    set_float(obj, "mirostat_eta", "sampler.", cfg.mirostat_eta);
    set_float(obj, "dry_multiplier", "sampler.", cfg.dry_multiplier);
    set_float(obj, "dry_base", "sampler.", cfg.dry_base);
    set_signed(obj, "dry_allowed_length", "sampler.", cfg.dry_allowed_length);
    set_signed(obj, "dry_penalty_last_n", "sampler.", cfg.dry_penalty_last_n);
    set_float(obj, "banned_token_bias", "sampler.", cfg.banned_token_bias);
    if (cfg.mode != "standard" && cfg.mode != "greedy" &&
        cfg.mode != "mirostat_v2" && cfg.mode != "dry") {
        throw std::runtime_error("config field 'sampler.mode' must be 'standard', 'greedy', 'mirostat_v2', or 'dry'");
    }
    if (!std::isfinite(cfg.temperature) || !std::isfinite(cfg.top_p) || !std::isfinite(cfg.min_p) ||
        !std::isfinite(cfg.penalty_repeat) || !std::isfinite(cfg.penalty_freq) ||
        !std::isfinite(cfg.penalty_present) || !std::isfinite(cfg.mirostat_tau) ||
        !std::isfinite(cfg.mirostat_eta) || !std::isfinite(cfg.dry_multiplier) ||
        !std::isfinite(cfg.dry_base) || !std::isfinite(cfg.banned_token_bias) ||
        cfg.banned_token_bias >= 0.0f ||
        ((cfg.mode == "standard" || cfg.mode == "dry") &&
            (cfg.top_k < 1 || cfg.top_p <= 0.0f || cfg.top_p > 1.0f || cfg.min_p < 0.0f || cfg.min_p > 1.0f)) ||
        (cfg.mode == "standard" && (cfg.temperature <= 0.0f || cfg.penalty_last_n < 0 ||
            cfg.penalty_repeat <= 0.0f || cfg.penalty_freq < 0.0f || cfg.penalty_present < 0.0f)) ||
        (cfg.mode == "mirostat_v2" && (cfg.mirostat_tau <= 0.0f || cfg.mirostat_eta <= 0.0f)) ||
        (cfg.mode == "dry" && (cfg.dry_multiplier < 0.0f || cfg.dry_base <= 0.0f ||
            cfg.dry_allowed_length < 0 || cfg.dry_penalty_last_n < 0))) {
        throw std::runtime_error("one or more sampler parameters are outside their valid range");
    }
}
void parse_generation(const Value::Object& obj, LlmConfig::Generation& cfg) {
    set_signed(obj, "grace_tokens", "generation.", cfg.grace_tokens);
    set_signed(obj, "max_token_repeat_streak", "generation.", cfg.max_token_repeat_streak);
}
void parse_session(const Value::Object& obj, SessionConfig& cfg) {
    set_string(obj, "default_session_id", "session.", cfg.default_session_id);
    set_unsigned(obj, "max_active_sessions", "session.", cfg.max_active_sessions);
    set_unsigned(obj, "idle_timeout_sec", "session.", cfg.idle_timeout_sec);
    if (const auto* v = find(obj, "eviction")) {
        std::string ev = string_value(*v, "session.eviction");
        if (ev == "lru") cfg.eviction = SessionConfig::EvictionPolicy::LRU;
        else if (ev == "fifo") cfg.eviction = SessionConfig::EvictionPolicy::FIFO;
        else if (ev == "none") cfg.eviction = SessionConfig::EvictionPolicy::None;
        else throw std::runtime_error("config field 'session.eviction' has unknown value: " + ev);
    }
}
} // anonymous

LlmConfig load_llm_config(const std::string& path) {
    std::string content = read_file(path);
    Value parsed = parse_file(content);
    const std::string root_path = "<root>";
    const auto& root = as_object(parsed, root_path);
    if (section(root, "embedding")) {
        throw std::runtime_error("embedding settings must be placed in a separate embedding config file");
    }
    if (section(root, "session")) {
        throw std::runtime_error("session settings belong in the runtime config file");
    }
    if (section(root, "kv_cache")) {
        throw std::runtime_error("reset_generate and anchor_turn are GenerationRequest options, not LLM config fields");
    }
    if (find(root, "persistent_cache_path")) {
        throw std::runtime_error("persistent_cache_path moved to global runtime config as engine.session_cache_path");
    }
    LlmConfig config;
    if (const auto* obj = section(root, "backend_options")) parse_backend(*obj, config.backend_options);
    if (const auto* obj = section(root, "open_rknpu2")) parse_open_rknpu2(*obj, config.open_rknpu2);
    set_string(root, "backend", "", config.backend);
    set_bool(root, "pin_in_memory", "", config.pin_in_memory);
    if (const auto* obj = section(root, "model")) parse_model(*obj, config.model);
    set_string(root, "system_prompt", "", config.system_prompt);
    set_string(root, "chat_template", "", config.chat_template);
    set_string(root, "thinking_mode", "", config.thinking_mode);
    set_string(root, "reasoning_format", "", config.reasoning_format);
    set_string(root, "session_id", "", config.session_id);
    set_bool(root, "persistent_cache", "", config.persistent_cache);
    if (config.thinking_mode != "auto" && config.thinking_mode != "enabled" &&
        config.thinking_mode != "disabled") {
        throw std::runtime_error("config field 'thinking_mode' must be 'auto', 'enabled', or 'disabled'");
    }
    if (config.reasoning_format != "none" && config.reasoning_format != "auto" &&
        config.reasoning_format != "deepseek" && config.reasoning_format != "deepseek-legacy") {
        throw std::runtime_error("config field 'reasoning_format' must be 'none', 'auto', 'deepseek', or 'deepseek-legacy'");
    }
    if (const auto* obj = section(root, "context")) parse_context(*obj, config.context);
    if (const auto* obj = section(root, "sampler")) parse_sampler(*obj, config.sampler);
    if (const auto* obj = section(root, "generation")) parse_generation(*obj, config.generation);
    if (config.model.path.empty()) {
        throw std::runtime_error("required config field 'model.path' is missing or empty");
    }
    return config;
}

EmbeddingConfig load_embedding_config(const std::string& path) {
    std::string content = read_file(path);
    Value parsed = parse_file(content);
    const std::string root_path = "<root>";
    const auto& root = as_object(parsed, root_path);
    if (section(root, "sampler") || section(root, "generation") ||
        section(root, "context") || section(root, "kv_cache")) {
        throw std::runtime_error("LLM settings must be placed in a separate LLM config file");
    }
    EmbeddingConfig config;
    set_string(root, "backend", "", config.backend);
    set_bool(root, "pin_in_memory", "", config.pin_in_memory);
    if (const auto* obj = section(root, "model")) {
        set_string(*obj, "path", "model.", config.model.path);
        set_unsigned(*obj, "n_ctx", "model.", config.model.n_ctx);
        set_unsigned(*obj, "n_batch", "model.", config.model.n_batch);
        if (const auto* v = find(*obj, "n_threads")) {
            if (v->is_string()) {
                const auto& s = v->as_string();
                if (s != "auto") {
                    try {
                        size_t pos = 0;
                        int parsed_threads = std::stoi(s, &pos);
                        if (pos != s.size() || parsed_threads <= 0) {
                            throw std::runtime_error("invalid");
                        }
                    } catch (...) {
                        throw std::runtime_error("embedding model.n_threads must be 'auto' or a positive integer");
                    }
                }
                config.model.n_threads = s;
            } else if (v->is_number()) {
                double n = v->as_number();
                if (!std::isfinite(n) || std::floor(n) != n || n < 1 ||
                    n > static_cast<double>(std::numeric_limits<int32_t>::max())) {
                    throw std::runtime_error("embedding model.n_threads must be 'auto' or a positive integer");
                }
                config.model.n_threads = std::to_string(static_cast<int32_t>(n));
            } else {
                throw std::runtime_error("embedding model.n_threads must be 'auto' or a positive integer");
            }
        }
    }
    if (const auto* embedding = section(root, "embedding")) {
        set_string(*embedding, "pooling", "embedding.", config.embedding.pooling);
        set_bool(*embedding, "normalize", "embedding.", config.embedding.normalize);
        set_signed(*embedding, "dimensions", "embedding.", config.embedding.dimensions);
    }
    if (const auto* obj = section(root, "processing")) {
        set_signed(*obj, "batch_size", "processing.", config.processing.batch_size);
    }
    if (config.model.path.empty()) {
        throw std::runtime_error("required config field 'model.path' is missing or empty");
    }
    if (config.model.n_ctx == 0 || config.model.n_batch == 0) {
        throw std::runtime_error("embedding model.n_ctx and model.n_batch must be greater than zero");
    }
    if (config.embedding.pooling != "auto" && config.embedding.pooling != "unspecified" &&
        config.embedding.pooling != "mean" && config.embedding.pooling != "cls" &&
        config.embedding.pooling != "last") {
        throw std::runtime_error("embedding.pooling must be auto, mean, cls, or last; this API returns one vector per text");
    }
    if (config.embedding.dimensions < 0) {
        throw std::runtime_error("embedding.dimensions must be zero (model default) or a positive expected dimension");
    }
    if (config.processing.batch_size <= 0) {
        throw std::runtime_error("processing.batch_size must be greater than zero");
    }
    return config;
}

EngineConfig load_engine_config(const std::string& path) {
    std::string content = read_file(path);
    Value parsed = parse_file(content);
    const std::string root_path = "<root>";
    const auto& root = as_object(parsed, root_path);

    EngineConfig config;

    const Value::Object* engine_obj = &root;
    if (const auto* obj = section(root, "engine")) {
        engine_obj = obj;
    }

    if (const auto* v = find(*engine_obj, "load_strategy")) {
        config.load_strategy = parse_load_strategy(string_value(*v, "engine.load_strategy"));
    }
    if (const auto* v = find(*engine_obj, "execution_mode")) {
        config.execution_mode = parse_execution_mode(string_value(*v, "engine.execution_mode"));
    }
    set_string(*engine_obj, "load_mode", "engine.", config.load_mode);
    set_string(*engine_obj, "lazy_mode", "engine.", config.lazy_mode);
    set_string(*engine_obj, "session_cache_path", "engine.", config.session_cache_path);
    set_unsigned(*engine_obj, "max_concurrency", "engine.", config.max_concurrency);
    set_unsigned(*engine_obj, "max_queue_size", "engine.", config.max_queue_size);
    set_unsigned(*engine_obj, "queue_timeout_ms", "engine.", config.queue_timeout_ms);
    set_unsigned(*engine_obj, "max_loaded_models", "engine.", config.max_loaded_models);
    if (const auto* dbs = section(*engine_obj, "default_backends")) {
        set_string(*dbs, "llm", "engine.default_backends.", config.default_backends.llm);
        set_string(*dbs, "embedding", "engine.default_backends.", config.default_backends.embedding);
        set_string(*dbs, "stt", "engine.default_backends.", config.default_backends.stt);
        set_string(*dbs, "tts", "engine.default_backends.", config.default_backends.tts);
    }

    if (const auto* bp = section(*engine_obj, "batch_pool")) {
        set_bool(*bp, "enabled", "engine.batch_pool.", config.batch_pool.enabled);
        set_unsigned(*bp, "embedding_batch_size", "engine.batch_pool.", config.batch_pool.embedding_batch_size);
        set_unsigned(*bp, "embedding_coalesce_ms", "engine.batch_pool.", config.batch_pool.embedding_coalesce_ms);
        set_unsigned(*bp, "embedding_cache_size", "engine.batch_pool.", config.batch_pool.embedding_cache_size);
        set_unsigned(*bp, "llm_max_batch_size", "engine.batch_pool.", config.batch_pool.llm_max_batch_size);
        set_unsigned(*bp, "llm_coalesce_ms", "engine.batch_pool.", config.batch_pool.llm_coalesce_ms);
        set_unsigned(*bp, "llm_max_seq_per_context", "engine.batch_pool.", config.batch_pool.llm_max_seq_per_context);
    }

    if (config.load_mode != "auto" && config.load_mode != "none" &&
        config.load_mode != "mmap" && config.load_mode != "mlock" &&
        config.load_mode != "mmap+mlock" && config.load_mode != "dio") {
        throw std::runtime_error("config field 'engine.load_mode' has unknown value: " + config.load_mode);
    }
    if (config.lazy_mode != "off" && config.lazy_mode != "auto" && config.lazy_mode != "on") {
        throw std::runtime_error("config field 'engine.lazy_mode' has unknown value: " + config.lazy_mode);
    }

    if (const auto* sess = section(*engine_obj, "session")) {
        parse_session(*sess, config.session);
    }

    set_string(*engine_obj, "backend_plugins_path", "engine.", config.backend_plugins_path);
    set_bool(*engine_obj, "enable_npu", "engine.", config.enable_npu);
    set_bool(*engine_obj, "verbose", "engine.", config.verbose);

    return config;
}

SttConfig load_stt_config(const std::string& path) {
    const auto parsed = parse_file(read_file(path));
    const auto& root = as_object(parsed, "<root>");
    SttConfig cfg;
    set_string(root, "backend", "", cfg.backend);
    set_bool(root, "pin_in_memory", "", cfg.pin_in_memory);
    if (const auto* model = section(root, "model")) {
        set_string(*model, "type", "model.", cfg.model.type);
        set_string(*model, "model_dir", "model.", cfg.model.model_dir);
        set_string(*model, "encoder_path", "model.", cfg.model.encoder_path);
        set_string(*model, "decoder_path", "model.", cfg.model.decoder_path);
        set_string(*model, "joiner_path", "model.", cfg.model.joiner_path);
        set_string(*model, "tokens_path", "model.", cfg.model.tokens_path);
        set_string(*model, "vad_model_path", "model.", cfg.model.vad_model_path);
        set_string(*model, "language", "model.", cfg.model.language);
        set_string(*model, "task", "model.", cfg.model.task);
        set_signed(*model, "n_threads", "model.", cfg.model.n_threads);
        set_string(*model, "provider", "model.", cfg.model.provider);
    }
    if (const auto* dec = section(root, "decoding")) {
        set_string(*dec, "method", "decoding.", cfg.decoding.method);
        set_signed(*dec, "max_active_paths", "decoding.", cfg.decoding.max_active_paths);
        set_bool(*dec, "enable_vad", "decoding.", cfg.decoding.enable_vad);
        set_float_exact(*dec, "vad_threshold", "decoding.", cfg.decoding.vad_threshold);
    }
    if (cfg.model.model_dir.empty() && cfg.model.encoder_path.empty()) {
        throw std::runtime_error("STT config wajib mengisi 'model.model_dir' atau 'model.encoder_path'");
    }
    if (cfg.model.n_threads <= 0) {
        throw std::runtime_error("STT model.n_threads harus > 0");
    }
    return cfg;
}

TtsConfig load_tts_config(const std::string& path) {
    const auto parsed = parse_file(read_file(path));
    const auto& root = as_object(parsed, "<root>");
    TtsConfig cfg;
    set_string(root, "backend", "", cfg.backend);
    set_bool(root, "pin_in_memory", "", cfg.pin_in_memory);
    if (const auto* model = section(root, "model")) {
        set_string(*model, "type", "model.", cfg.model.type);
        set_string(*model, "model_path", "model.", cfg.model.model_path);
        set_string(*model, "tokens_path", "model.", cfg.model.tokens_path);
        set_string(*model, "lexicon_path", "model.", cfg.model.lexicon_path);
        set_string(*model, "data_dir", "model.", cfg.model.data_dir);
        set_string(*model, "voices_path", "model.", cfg.model.voices_path);
        set_string(*model, "vocoder_path", "model.", cfg.model.vocoder_path);
        set_signed(*model, "n_threads", "model.", cfg.model.n_threads);
        set_string(*model, "provider", "model.", cfg.model.provider);
    }
    if (const auto* syn = section(root, "synthesis")) {
        set_signed(*syn, "default_speaker_id", "synthesis.", cfg.synthesis.default_speaker_id);
        set_float_exact(*syn, "default_speed", "synthesis.", cfg.synthesis.default_speed);
        set_float_exact(*syn, "noise_scale", "synthesis.", cfg.synthesis.noise_scale);
        set_float_exact(*syn, "noise_scale_w", "synthesis.", cfg.synthesis.noise_scale_w);
        set_float_exact(*syn, "length_scale", "synthesis.", cfg.synthesis.length_scale);
    }
    if (cfg.model.model_path.empty() || cfg.model.tokens_path.empty()) {
        throw std::runtime_error("TTS config wajib mengisi 'model.model_path' dan 'model.tokens_path'");
    }
    if (cfg.model.n_threads <= 0 || cfg.synthesis.default_speed <= 0.0f) {
        throw std::runtime_error("TTS model.n_threads dan synthesis.default_speed harus > 0");
    }
    return cfg;
}

} // namespace simulacrum::engine
