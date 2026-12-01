#include "rag-store/store_config.hpp"
#include "config/json_parser.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace simulacrum::rag {
namespace {

std::string read_file_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open config file: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    if (!f.good() && !f.eof()) throw std::runtime_error("cannot read config file: " + path);
    return ss.str();
}

VectorPrecision parse_precision(const std::string& s) {
    if (s == "float32") return VectorPrecision::Float32;
    if (s == "float16") return VectorPrecision::Float16;
    if (s == "int8")    return VectorPrecision::Int8;
    throw std::runtime_error("unknown vector precision: " + s);
}

DistanceMetric parse_metric(const std::string& s) {
    if (s == "cosine")    return DistanceMetric::Cosine;
    if (s == "dot")       return DistanceMetric::DotProduct;
    if (s == "euclidean") return DistanceMetric::Euclidean;
    throw std::runtime_error("unknown distance metric: " + s);
}

FullPolicy parse_full_policy(const std::string& s) {
    if (s == "reject")       return FullPolicy::Reject;
    if (s == "evict_oldest") return FullPolicy::EvictOldest;
    throw std::runtime_error("unknown full_policy: " + s);
}

StorageMode parse_storage_mode(const std::string& s) {
    if (s == "disk")          return StorageMode::Disk;
    if (s == "ephemeral_ram") return StorageMode::EphemeralRam;
    throw std::runtime_error("unknown storage_mode: " + s);
}

JournalMode parse_journal_mode(const std::string& s) {
    if (s == "truncate") return JournalMode::Truncate;
    if (s == "wal")      return JournalMode::Wal;
    throw std::runtime_error("unknown journal_mode: " + s);
}

void parse_store_object(const json::Value::Object& obj, const std::string& prefix, StoreConfig& cfg) {
    if (const auto* v = json::find(obj, "storage_mode")) {
        cfg.storage_mode = parse_storage_mode(json::string_value(*v, prefix + "storage_mode"));
    }
    json::set_string(obj, "db_path", prefix, cfg.db_path);
    if (cfg.storage_mode == StorageMode::EphemeralRam) {
        if (!cfg.db_path.empty()) {
            throw std::runtime_error(prefix + "db_path must be empty when storage_mode is ephemeral_ram");
        }
    } else if (!cfg.db_path.empty() && !std::filesystem::path(cfg.db_path).is_absolute()) {
        throw std::runtime_error(prefix + "db_path must be an absolute path");
    }

    json::set_bool(obj, "lock_memory", prefix, cfg.lock_memory);
    json::set_bool(obj, "strict_mlock", prefix, cfg.strict_mlock);

    json::set_signed(obj, "dimension", prefix, cfg.dimension);
    if (cfg.dimension < 0) throw std::runtime_error(prefix + "dimension must be >= 0");

    if (const auto* v = json::find(obj, "precision")) {
        cfg.precision = parse_precision(json::string_value(*v, prefix + "precision"));
    }
    if (const auto* v = json::find(obj, "metric")) {
        cfg.metric = parse_metric(json::string_value(*v, prefix + "metric"));
    }
    json::set_string(obj, "space_id", prefix, cfg.space_id);

    json::set_unsigned(obj, "max_ram_bytes", prefix, cfg.max_ram_bytes);
    json::set_unsigned(obj, "max_entries", prefix, cfg.max_entries);
    if (const auto* v = json::find(obj, "full_policy")) {
        cfg.full_policy = parse_full_policy(json::string_value(*v, prefix + "full_policy"));
    }

    json::set_signed(obj, "sqlite_cache_kb", prefix, cfg.sqlite_cache_kb);
    if (cfg.sqlite_cache_kb <= 0) throw std::runtime_error(prefix + "sqlite_cache_kb must be > 0");
    json::set_signed(obj, "sqlite_busy_timeout_ms", prefix, cfg.sqlite_busy_timeout_ms);
    if (cfg.sqlite_busy_timeout_ms < 0) {
        throw std::runtime_error(prefix + "sqlite_busy_timeout_ms must be >= 0");
    }
    if (const auto* v = json::find(obj, "journal_mode")) {
        cfg.journal_mode = parse_journal_mode(json::string_value(*v, prefix + "journal_mode"));
    }
    json::set_unsigned(obj, "flush_threshold_ops", prefix, cfg.flush_threshold_ops);
    json::set_unsigned(obj, "flush_threshold_bytes", prefix, cfg.flush_threshold_bytes);
    json::set_bool(obj, "auto_flush_on_close", prefix, cfg.auto_flush_on_close);
}

} // namespace

StoreConfig load_store_config(const std::string& path, const StoreConfig& defaults) {
    auto parsed = json::parse_text(read_file_text(path));
    const auto root = json::as_object(parsed, "<root>");
    const auto* target = json::section(root, "store");
    StoreConfig cfg = defaults;
    parse_store_object(target ? *target : root, target ? "store." : "", cfg);
    return cfg;
}

ManagerConfig load_manager_config(const std::string& path) {
    auto parsed = json::parse_text(read_file_text(path));
    const auto root = json::as_object(parsed, "<root>");
    const auto* target = json::section(root, "manager");
    const auto& obj = target ? *target : root;
    const std::string prefix = target ? "manager." : "";

    ManagerConfig cfg;
    json::set_unsigned(obj, "max_total_ram_bytes", prefix, cfg.max_total_ram_bytes);
    json::set_bool(obj, "flush_on_evict", prefix, cfg.flush_on_evict);
    json::set_bool(obj, "allow_ephemeral_evict", prefix, cfg.allow_ephemeral_evict);
    if (const auto* def_store = json::section(obj, "default_store")) {
        parse_store_object(*def_store, prefix + "default_store.", cfg.default_store_config);
    }
    return cfg;
}

} // namespace simulacrum::rag
