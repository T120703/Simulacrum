#include "machina/config.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

namespace simulacrum::machina {
namespace {
using Json = nlohmann::json;

Json read_json_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open config file: " + path);
    std::ostringstream buf;
    buf << file.rdbuf();
    if (file.bad()) throw std::runtime_error("cannot read config file: " + path);
    try { return Json::parse(buf.str()); }
    catch (const Json::parse_error& e) { throw std::runtime_error("JSON parse error in '" + path + "': " + e.what()); }
}
void require_object(const Json& j, const std::string& field) {
    if (!j.is_object()) throw std::runtime_error("config field '" + field + "' must be a JSON object");
}
void read_string(const Json& obj, const char* key, const std::string& prefix, std::string& out) {
    const auto it = obj.find(key);
    if (it == obj.end()) return;
    if (!it->is_string()) throw std::runtime_error("config field '" + prefix + key + "' must be a string");
    out = it->get<std::string>();
}
void read_bool(const Json& obj, const char* key, const std::string& prefix, bool& out) {
    const auto it = obj.find(key);
    if (it == obj.end()) return;
    if (!it->is_boolean()) throw std::runtime_error("config field '" + prefix + key + "' must be a boolean");
    out = it->get<bool>();
}
template <typename T>
void read_unsigned(const Json& obj, const char* key, const std::string& prefix, T& out) {
    const auto it = obj.find(key);
    if (it == obj.end()) return;
    if (!it->is_number_integer() && !it->is_number_unsigned())
        throw std::runtime_error("config field '" + prefix + key + "' must be a non-negative integer");
    if (it->is_number_unsigned()) {
        const uint64_t v = it->get<uint64_t>();
        if (v > static_cast<uint64_t>(std::numeric_limits<T>::max()))
            throw std::runtime_error("config field '" + prefix + key + "' is out of range");
        out = static_cast<T>(v);
    } else {
        const int64_t v = it->get<int64_t>();
        if (v < 0 || static_cast<uint64_t>(v) > static_cast<uint64_t>(std::numeric_limits<T>::max()))
            throw std::runtime_error("config field '" + prefix + key + "' is out of range");
        out = static_cast<T>(v);
    }
}
template <typename T>
void read_signed(const Json& obj, const char* key, const std::string& prefix, T& out) {
    const auto it = obj.find(key);
    if (it == obj.end()) return;
    if (!it->is_number_integer() && !it->is_number_unsigned())
        throw std::runtime_error("config field '" + prefix + key + "' must be an integer");
    if (it->is_number_unsigned()) {
        const uint64_t v = it->get<uint64_t>();
        if (v > static_cast<uint64_t>(std::numeric_limits<T>::max()))
            throw std::runtime_error("config field '" + prefix + key + "' is out of range");
        out = static_cast<T>(v);
    } else {
        const int64_t v = it->get<int64_t>();
        if (v < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
            v > static_cast<int64_t>(std::numeric_limits<T>::max()))
            throw std::runtime_error("config field '" + prefix + key + "' is out of range");
        out = static_cast<T>(v);
    }
}
void read_float(const Json& obj, const char* key, const std::string& prefix, float& out) {
    const auto it = obj.find(key);
    if (it == obj.end()) return;
    if (!it->is_number()) throw std::runtime_error("config field '" + prefix + key + "' must be a number");
    const double d = it->get<double>();
    if (!std::isfinite(d) || d < -static_cast<double>(std::numeric_limits<float>::max()) ||
        d > static_cast<double>(std::numeric_limits<float>::max()))
        throw std::runtime_error("config field '" + prefix + key + "' is outside float range");
    out = static_cast<float>(d);
}
BackendConfigMap parse_backends_section(const Json& root, const std::string& prefix) {
    BackendConfigMap result;
    const auto it = root.find("backends");
    if (it == root.end()) return result;
    require_object(*it, prefix + "backends");
    for (auto b = it->begin(); b != it->end(); ++b) {
        if (b.key().empty()) throw std::runtime_error("backend group name in '" + prefix + "backends' cannot be empty");
        require_object(b.value(), prefix + "backends." + b.key());
        BackendOptionMap opts;
        for (auto o = b.value().begin(); o != b.value().end(); ++o) {
            const std::string field = prefix + "backends." + b.key() + "." + o.key();
            const Json& v = o.value();
            if (v.is_boolean()) opts.emplace(o.key(), v.get<bool>());
            else if (v.is_number_unsigned()) {
                const uint64_t n = v.get<uint64_t>();
                if (n > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
                    throw std::runtime_error("option '" + field + "' exceeds int64 range");
                opts.emplace(o.key(), static_cast<int64_t>(n));
            } else if (v.is_number_integer()) opts.emplace(o.key(), v.get<int64_t>());
            else if (v.is_number_float()) {
                const double n = v.get<double>();
                if (!std::isfinite(n)) throw std::runtime_error("option '" + field + "' must be a finite number");
                opts.emplace(o.key(), n);
            } else if (v.is_string()) opts.emplace(o.key(), v.get<std::string>());
            else throw std::runtime_error("option '" + field + "' must be bool, number, or string");
        }
        result.emplace(b.key(), std::move(opts));
    }
    return result;
}
void parse_sampler(const Json& obj, SamplerParams& s) {
    require_object(obj, "params.sampler");
    read_string(obj, "mode", "params.sampler.", s.mode);
    read_float(obj, "temperature", "params.sampler.", s.temperature);
    read_float(obj, "top_p", "params.sampler.", s.top_p);
    read_float(obj, "min_p", "params.sampler.", s.min_p);
    read_signed(obj, "top_k", "params.sampler.", s.top_k);
    read_signed(obj, "penalty_last_n", "params.sampler.", s.penalty_last_n);
    read_float(obj, "penalty_repeat", "params.sampler.", s.penalty_repeat);
    read_float(obj, "penalty_freq", "params.sampler.", s.penalty_freq);
    read_float(obj, "penalty_present", "params.sampler.", s.penalty_present);
    read_unsigned(obj, "seed", "params.sampler.", s.seed);
    read_float(obj, "mirostat_tau", "params.sampler.", s.mirostat_tau);
    read_float(obj, "mirostat_eta", "params.sampler.", s.mirostat_eta);
    read_float(obj, "dry_multiplier", "params.sampler.", s.dry_multiplier);
    read_float(obj, "dry_base", "params.sampler.", s.dry_base);
    read_signed(obj, "dry_allowed_length", "params.sampler.", s.dry_allowed_length);
    read_signed(obj, "dry_penalty_last_n", "params.sampler.", s.dry_penalty_last_n);
    read_float(obj, "banned_token_bias", "params.sampler.", s.banned_token_bias);
    if (s.mode != "standard" && s.mode != "greedy" && s.mode != "mirostat_v2" && s.mode != "dry")
        throw std::runtime_error("params.sampler.mode must be 'standard', 'greedy', 'mirostat_v2', or 'dry'");
    if (s.banned_token_bias >= 0.0f ||
        ((s.mode == "standard" || s.mode == "dry") &&
         (s.top_k < 1 || s.top_p <= 0.0f || s.top_p > 1.0f || s.min_p < 0.0f || s.min_p > 1.0f)) ||
        (s.mode == "standard" && (s.temperature <= 0.0f || s.penalty_last_n < 0 || s.penalty_repeat <= 0.0f ||
                                   s.penalty_freq < 0.0f || s.penalty_present < 0.0f)) ||
        (s.mode == "mirostat_v2" && (s.mirostat_tau <= 0.0f || s.mirostat_eta <= 0.0f)) ||
        (s.mode == "dry" && (s.dry_multiplier < 0.0f || s.dry_base <= 0.0f || s.dry_allowed_length < 0 || s.dry_penalty_last_n < 0)))
        throw std::runtime_error("params.sampler contains out-of-range values");
}
LlmParams parse_llm_params(const Json& obj) {
    require_object(obj, "params");
    LlmParams p;
    read_string(obj, "system_prompt", "params.", p.system_prompt);
    read_string(obj, "chat_template", "params.", p.chat_template);
    read_string(obj, "thinking_mode", "params.", p.thinking_mode);
    read_string(obj, "reasoning_format", "params.", p.reasoning_format);
    read_signed(obj, "max_token_repeat_streak", "params.", p.max_token_repeat_streak);
    if (const auto it = obj.find("sampler"); it != obj.end()) parse_sampler(*it, p.sampler);
    if (p.thinking_mode != "auto" && p.thinking_mode != "enabled" && p.thinking_mode != "disabled")
        throw std::runtime_error("params.thinking_mode must be 'auto', 'enabled', or 'disabled'");
    if (p.reasoning_format != "none" && p.reasoning_format != "auto" && p.reasoning_format != "deepseek" && p.reasoning_format != "deepseek-legacy")
        throw std::runtime_error("params.reasoning_format must be 'none', 'auto', 'deepseek', or 'deepseek-legacy'");
    return p;
}
EmbeddingParams parse_embedding_params(const Json& obj) {
    require_object(obj, "params");
    EmbeddingParams p;
    read_string(obj, "pooling", "params.", p.pooling);
    read_bool(obj, "normalize", "params.", p.normalize);
    read_signed(obj, "dimensions", "params.", p.dimensions);
    read_signed(obj, "batch_size", "params.", p.batch_size);
    if (p.pooling != "auto" && p.pooling != "unspecified" && p.pooling != "mean" && p.pooling != "cls" && p.pooling != "last")
        throw std::runtime_error("params.pooling must be auto, unspecified, mean, cls, or last");
    if (p.dimensions < 0) throw std::runtime_error("params.dimensions must be >= 0");
    if (p.batch_size <= 0) throw std::runtime_error("params.batch_size must be > 0");
    return p;
}
SttParams parse_stt_params(const Json& obj) {
    require_object(obj, "params");
    SttParams p;
    read_string(obj, "language", "params.", p.language);
    read_string(obj, "task", "params.", p.task);
    read_string(obj, "decoding_method", "params.", p.decoding_method);
    read_signed(obj, "max_active_paths", "params.", p.max_active_paths);
    read_bool(obj, "enable_vad", "params.", p.enable_vad);
    read_float(obj, "vad_threshold", "params.", p.vad_threshold);
    if (p.max_active_paths <= 0) throw std::runtime_error("params.max_active_paths must be > 0");
    if (p.vad_threshold < 0.0f || p.vad_threshold > 1.0f) throw std::runtime_error("params.vad_threshold must be in [0.0, 1.0]");
    return p;
}
TtsParams parse_tts_params(const Json& obj) {
    require_object(obj, "params");
    TtsParams p;
    read_signed(obj, "default_speaker_id", "params.", p.default_speaker_id);
    read_float(obj, "default_speed", "params.", p.default_speed);
    if (p.default_speed <= 0.0f) throw std::runtime_error("params.default_speed must be > 0");
    return p;
}
} // namespace

MachinaConfig load_machina_config(const std::string& path) {
    const Json root = read_json_file(path);
    require_object(root, "<root>");
    const Json* target = &root;
    std::string prefix;
    if (const auto it = root.find("machina"); it != root.end()) { require_object(*it, "machina"); target = &*it; prefix = "machina."; }
    MachinaConfig cfg;
    if (const auto it = target->find("load_strategy"); it != target->end()) {
        if (!it->is_string()) throw std::runtime_error("config field '" + prefix + "load_strategy' must be a string");
        const auto s = it->get<std::string>();
        if (s != "lazy" && s != "sequential" && s != "concurrent" && s != "parallel") throw std::runtime_error("unknown load_strategy: " + s);
        cfg.load_strategy = parse_load_strategy(s);
    }
    if (const auto it = target->find("execution_mode"); it != target->end()) {
        if (!it->is_string()) throw std::runtime_error("config field '" + prefix + "execution_mode' must be a string");
        const auto s = it->get<std::string>();
        if (s != "per_session" && s != "sequential" && s != "pooled") throw std::runtime_error("unknown execution_mode: " + s);
        cfg.execution_mode = parse_execution_mode(s);
    }
    read_unsigned(*target, "max_concurrency", prefix, cfg.max_concurrency);
    read_unsigned(*target, "max_queue_size", prefix, cfg.max_queue_size);
    read_unsigned(*target, "queue_timeout_ms", prefix, cfg.queue_timeout_ms);
    read_unsigned(*target, "max_loaded_models", prefix, cfg.max_loaded_models);
    read_string(*target, "session_cache_path", prefix, cfg.session_cache_path);
    read_bool(*target, "verbose", prefix, cfg.verbose);
    if (const auto it = target->find("default_backends"); it != target->end()) {
        require_object(*it, prefix + "default_backends"); const std::string p = prefix + "default_backends.";
        read_string(*it, "llm", p, cfg.default_backends.llm); read_string(*it, "embedding", p, cfg.default_backends.embedding);
        read_string(*it, "stt", p, cfg.default_backends.stt); read_string(*it, "tts", p, cfg.default_backends.tts);
    }
    if (const auto it = target->find("batch_pool"); it != target->end()) {
        require_object(*it, prefix + "batch_pool"); const std::string p = prefix + "batch_pool.";
        read_bool(*it, "enabled", p, cfg.batch_pool.enabled); read_unsigned(*it, "embedding_batch_size", p, cfg.batch_pool.embedding_batch_size);
        read_unsigned(*it, "embedding_coalesce_ms", p, cfg.batch_pool.embedding_coalesce_ms); read_unsigned(*it, "embedding_cache_size", p, cfg.batch_pool.embedding_cache_size);
        read_unsigned(*it, "llm_max_batch_size", p, cfg.batch_pool.llm_max_batch_size); read_unsigned(*it, "llm_coalesce_ms", p, cfg.batch_pool.llm_coalesce_ms);
        read_unsigned(*it, "llm_max_seq_per_context", p, cfg.batch_pool.llm_max_seq_per_context);
    }
    if (const auto it = target->find("session"); it != target->end()) {
        require_object(*it, prefix + "session"); const std::string p = prefix + "session.";
        read_string(*it, "default_session_id", p, cfg.session.default_session_id); read_unsigned(*it, "max_active_sessions", p, cfg.session.max_active_sessions);
        read_unsigned(*it, "idle_timeout_sec", p, cfg.session.idle_timeout_sec);
        if (const auto ev = it->find("eviction"); ev != it->end()) {
            if (!ev->is_string()) throw std::runtime_error("config field '" + p + "eviction' must be a string");
            const auto s = ev->get<std::string>();
            if (s == "lru") cfg.session.eviction = SessionConfig::EvictionPolicy::LRU;
            else if (s == "fifo") cfg.session.eviction = SessionConfig::EvictionPolicy::FIFO;
            else if (s == "none") cfg.session.eviction = SessionConfig::EvictionPolicy::None;
            else throw std::runtime_error("unknown session.eviction: " + s);
        }
    }
    cfg.backends = parse_backends_section(*target, prefix);
    return cfg;
}

ModelConfig load_model_config(const std::string& path) {
    const Json root = read_json_file(path);
    require_object(root, "<root>");
    ModelConfig cfg;
    std::string modality;
    read_string(root, "modality", "", modality);
    cfg.modality = parse_modality(modality);
    if (cfg.modality == Modality::Auto) throw std::runtime_error("required config field 'modality' must be 'llm', 'embedding', 'stt', or 'tts'");
    read_string(root, "backend", "", cfg.backend); read_string(root, "path", "", cfg.path);
    if (cfg.path.empty()) throw std::runtime_error("required config field 'path' is missing or empty");
    read_bool(root, "pin_in_memory", "", cfg.pin_in_memory); read_unsigned(root, "context_length", "", cfg.context_length);
    read_string(root, "session_id", "", cfg.session_id); read_bool(root, "persistent_cache", "", cfg.persistent_cache);
    if (const auto it = root.find("threads"); it != root.end()) {
        if (it->is_string()) {
            if (it->get<std::string>() != "auto") throw std::runtime_error("config field 'threads' must be 'auto' or an integer >= 0");
            cfg.threads = 0;
        } else {
            read_signed(root, "threads", "", cfg.threads);
            if (cfg.threads < 0) throw std::runtime_error("config field 'threads' must be >= 0");
        }
    }
    if (const auto it = root.find("params"); it != root.end()) {
        switch (cfg.modality) {
            case Modality::Llm: cfg.llm = parse_llm_params(*it); break;
            case Modality::Embedding: cfg.embedding = parse_embedding_params(*it); break;
            case Modality::Stt: cfg.stt = parse_stt_params(*it); break;
            case Modality::Tts: cfg.tts = parse_tts_params(*it); break;
            case Modality::Auto: break;
        }
    }
    cfg.backends = parse_backends_section(root, "");
    return cfg;
}

} // namespace simulacrum::machina
