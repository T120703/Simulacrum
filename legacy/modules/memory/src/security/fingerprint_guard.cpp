#include "memory/fingerprint_guard.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::memory {

namespace fs = std::filesystem;

namespace {

bool parse_prec(const std::string& s, VectorPrecisionMode& out) {
    if (s == "float32") { out = VectorPrecisionMode::Float32; return true; }
    if (s == "float16") { out = VectorPrecisionMode::Float16; return true; }
    if (s == "int8")    { out = VectorPrecisionMode::Int8;    return true; }
    return false;
}

bool parse_met(const std::string& s, DistanceMetricMode& out) {
    if (s == "cosine")    { out = DistanceMetricMode::Cosine;     return true; }
    if (s == "dot")       { out = DistanceMetricMode::DotProduct; return true; }
    if (s == "euclidean") { out = DistanceMetricMode::Euclidean;  return true; }
    return false;
}

} // namespace

FingerprintGuard::FingerprintGuard(std::string storage_dir)
    : storage_dir_(std::move(storage_dir)) {}

std::string FingerprintGuard::manifest_path() const {
    return (fs::path(storage_dir_) / "embedding_fingerprint.json").string();
}

std::string FingerprintGuard::search_index_dir() const {
    return (fs::path(storage_dir_) / "search_index").string();
}

std::string FingerprintGuard::compute_fnv1a64_hex(const std::string& data) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : data) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "fnv1a64:" << std::hex << std::setw(16) << std::setfill('0') << hash;
    return oss.str();
}

std::string FingerprintGuard::compute_manifest_checksum(const FingerprintManifest& m) {
    std::ostringstream canonical;
    canonical.imbue(std::locale::classic());
    canonical << m.schema_version << "|"
              << m.status << "|"
              << m.index_generation << "|"
              << m.embedding.canonical_string() << "|"
              << m.embedding_hash << "|"
              << vector_precision_name(m.precision) << "|"
              << distance_metric_name(m.metric) << "|";
    for (const auto& g : m.groups) canonical << g << ",";
    return compute_fnv1a64_hex(canonical.str());
}

FingerprintManifest FingerprintGuard::build_expected(const EmbeddingIdentityInfo& identity,
                                                     const MemoryConfig& config,
                                                     std::vector<std::string> searchable_groups,
                                                     uint64_t generation,
                                                     const std::string& status) {
    std::sort(searchable_groups.begin(), searchable_groups.end());
    searchable_groups.erase(std::unique(searchable_groups.begin(), searchable_groups.end()),
                            searchable_groups.end());

    FingerprintManifest m;
    m.schema_version   = 1;
    m.status           = status;
    m.index_generation = generation;
    m.embedding        = identity;
    m.embedding_hash   = compute_fnv1a64_hex(identity.canonical_string());
    m.precision        = config.vector_precision;
    m.metric           = config.distance_metric;
    m.groups           = std::move(searchable_groups);
    m.checksum         = compute_manifest_checksum(m);
    return m;
}

bool FingerprintGuard::has_any_search_index_files() const {
    std::error_code ec;
    const fs::path dir(search_index_dir());
    if (!fs::is_directory(dir, ec)) return false;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_regular_file()) return true;
    }
    return false;
}

FingerprintCheckResult FingerprintGuard::verify(const FingerprintManifest& expected) const {
    FingerprintCheckResult res;
    std::error_code ec;
    const fs::path mpath(manifest_path());

    if (!fs::is_regular_file(mpath, ec)) {
        if (has_any_search_index_files()) {
            res.state  = FingerprintCheckState::MissingOrCorrupted;
            res.detail = "File embedding_fingerprint.json hilang padahal folder search_index/ berisi data";
            return res;
        }
        res.state  = FingerprintCheckState::FreshDirectory;
        res.detail = "Folder memory baru; siap menulis embedding_fingerprint.json";
        return res;
    }

    try {
        std::ifstream f(mpath, std::ios::binary);
        if (!f) {
            res.state  = FingerprintCheckState::MissingOrCorrupted;
            res.detail = "Gagal membaca embedding_fingerprint.json";
            return res;
        }
        nlohmann::json j = nlohmann::json::parse(f);
        if (!j.is_object()) throw std::runtime_error("root bukan object");

        FingerprintManifest loaded;
        loaded.schema_version   = j.at("schema_version").get<int32_t>();
        loaded.status           = j.at("status").get<std::string>();
        loaded.index_generation = j.at("index_generation").get<uint64_t>();
        loaded.checksum         = j.at("checksum").get<std::string>();

        const auto& je = j.at("embedding");
        loaded.embedding.model_id              = je.at("model_id").get<std::string>();
        loaded.embedding.model_version         = je.at("model_version").get<std::string>();
        loaded.embedding.dimension             = je.at("dimension").get<int32_t>();
        loaded.embedding.pooling               = je.at("pooling").get<std::string>();
        loaded.embedding.normalize             = je.at("normalize").get<bool>();
        loaded.embedding.preprocessing_version = je.at("preprocessing_version").get<std::string>();
        loaded.embedding_hash                  = je.at("fingerprint").get<std::string>();

        const auto& ji = j.at("index_config");
        if (!parse_prec(ji.at("precision").get<std::string>(), loaded.precision) ||
            !parse_met(ji.at("metric").get<std::string>(), loaded.metric)) {
            throw std::runtime_error("precision/metric tidak dikenal");
        }
        loaded.groups = ji.at("groups").get<std::vector<std::string>>();
        std::sort(loaded.groups.begin(), loaded.groups.end());

        // 1. Cek integritas checksum manifest
        if (loaded.checksum != compute_manifest_checksum(loaded) ||
            loaded.embedding_hash != compute_fnv1a64_hex(loaded.embedding.canonical_string())) {
            res.state    = FingerprintCheckState::MissingOrCorrupted;
            res.detail   = "Checksum embedding_fingerprint.json tidak cocok (file korup/dimodifikasi)";
            res.existing = std::move(loaded);
            return res;
        }

        res.existing = loaded;

        // 2. Cek apakah rebuild sebelumnya terputus crash
        if (loaded.status != "ready") {
            res.state  = FingerprintCheckState::InterruptedRebuild;
            res.detail = "Status manifest '" + loaded.status + "' menandakan rebuild sebelumnya terputus";
            return res;
        }

        // 3. Bandingkan detail ruang embedding & konfigurasi indeks
        std::vector<std::string> diffs;
        if (loaded.embedding.model_id != expected.embedding.model_id) {
            diffs.push_back("model_id: '" + loaded.embedding.model_id + "' != '" + expected.embedding.model_id + "'");
        }
        if (loaded.embedding.model_version != expected.embedding.model_version) {
            diffs.push_back("model_version berubah");
        }
        if (loaded.embedding.dimension != expected.embedding.dimension) {
            diffs.push_back("dimension: " + std::to_string(loaded.embedding.dimension) +
                            " != " + std::to_string(expected.embedding.dimension));
        }
        if (loaded.embedding.pooling != expected.embedding.pooling) {
            diffs.push_back("pooling: '" + loaded.embedding.pooling + "' != '" + expected.embedding.pooling + "'");
        }
        if (loaded.embedding.normalize != expected.embedding.normalize) {
            diffs.push_back("normalize berbeda");
        }
        if (loaded.embedding.preprocessing_version != expected.embedding.preprocessing_version) {
            diffs.push_back("preprocessing_version berbeda");
        }
        if (loaded.precision != expected.precision) {
            diffs.push_back("precision: '" + std::string(vector_precision_name(loaded.precision)) +
                            "' != '" + vector_precision_name(expected.precision) + "'");
        }
        if (loaded.metric != expected.metric) {
            diffs.push_back("metric: '" + std::string(distance_metric_name(loaded.metric)) +
                            "' != '" + distance_metric_name(expected.metric) + "'");
        }
        if (loaded.groups != expected.groups) {
            diffs.push_back("daftar storage_groups searchable berubah");
        }

        if (!diffs.empty()) {
            std::string msg = "Embedding fingerprint mismatch: ";
            for (size_t i = 0; i < diffs.size(); ++i) {
                if (i > 0) msg += "; ";
                msg += diffs[i];
            }
            res.state  = FingerprintCheckState::Mismatch;
            res.detail = std::move(msg);
            return res;
        }

        res.state  = FingerprintCheckState::Matched;
        res.detail = "OK";
        return res;
    } catch (const std::exception& e) {
        res.state  = FingerprintCheckState::MissingOrCorrupted;
        res.detail = std::string("Gagal mem-parse embedding_fingerprint.json: ") + e.what();
        return res;
    }
}

Result<void> FingerprintGuard::write_atomic(const FingerprintManifest& input_manifest) const {
    FingerprintManifest m = input_manifest;
    std::sort(m.groups.begin(), m.groups.end());
    m.embedding_hash = compute_fnv1a64_hex(m.embedding.canonical_string());
    m.checksum       = compute_manifest_checksum(m);

    std::error_code ec;
    fs::create_directories(storage_dir_, ec);
    if (ec) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal membuat folder penyimpanan: " + ec.message());
    }

    nlohmann::json j = {
        {"schema_version",   m.schema_version},
        {"status",           m.status},
        {"index_generation", m.index_generation},
        {"embedding", {
            {"model_id",              m.embedding.model_id},
            {"model_version",         m.embedding.model_version},
            {"dimension",             m.embedding.dimension},
            {"pooling",               m.embedding.pooling},
            {"normalize",             m.embedding.normalize},
            {"preprocessing_version", m.embedding.preprocessing_version},
            {"fingerprint",           m.embedding_hash}
        }},
        {"index_config", {
            {"precision", vector_precision_name(m.precision)},
            {"metric",    distance_metric_name(m.metric)},
            {"groups",    m.groups}
        }},
        {"checksum", m.checksum}
    };

    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path target(manifest_path());
    const fs::path tmp(manifest_path() + ".tmp." + std::to_string(tick));

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                       "Gagal membuat file sementara: " + tmp.string());
        }
        out << j.dump(2) << "\n";
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                       "Gagal menulis embedding_fingerprint.json");
        }
    }

    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal rename atomik embedding_fingerprint.json: " + ec.message());
    }
    return Result<void>::success();
}

Result<void> FingerprintGuard::begin_rebuild(const FingerprintManifest& target,
                                             uint64_t next_generation) const {
    FingerprintManifest m = target;
    m.status           = "rebuilding";
    m.index_generation = next_generation;
    return write_atomic(m);
}

Result<void> FingerprintGuard::finish_rebuild(const FingerprintManifest& target,
                                              uint64_t generation) const {
    FingerprintManifest m = target;
    m.status           = "ready";
    m.index_generation = generation;
    return write_atomic(m);
}

} // namespace simulacrum::memory
