#include "memoria/embedding/fingerprint_guard.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace simulacrum::memoria {
namespace fs = std::filesystem;
namespace {

std::string canonical_manifest_data(const FingerprintManifest& manifest) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << manifest.schema_version << '|' << manifest.status << '|' << manifest.index_generation << '|'
        << manifest.embedding.canonical_string() << '|' << manifest.embedding_hash << '|'
        << vector_precision_name(manifest.precision) << '|' << distance_metric_name(manifest.metric) << '|';
    for (const auto& sector : manifest.sectors) out << sector << ',';
    return out.str();
}

Json manifest_to_json(const FingerprintManifest& manifest) {
    return Json{
        {"schema_version", manifest.schema_version},
        {"status", manifest.status},
        {"index_generation", manifest.index_generation},
        {"embedding", {
            {"model_id", manifest.embedding.model_id},
            {"model_version", manifest.embedding.model_version},
            {"dimension", manifest.embedding.dimension},
            {"pooling", manifest.embedding.pooling},
            {"normalize", manifest.embedding.normalize},
            {"preprocessing_version", manifest.embedding.preprocessing_version},
            {"document_prompt_template", manifest.embedding.document_prompt_template},
            {"empty_title_fallback", manifest.embedding.empty_title_fallback},
            {"mrl_dimension", manifest.embedding.mrl_dimension},
            {"fingerprint", manifest.embedding_hash}
        }},
        {"index_config", {
            {"precision", vector_precision_name(manifest.precision)},
            {"metric", distance_metric_name(manifest.metric)},
            {"sectors", manifest.sectors}
        }},
        {"checksum", manifest.checksum}
    };
}

FingerprintManifest parse_manifest(const Json& json) {
    if (!json.is_object()) throw std::runtime_error("manifest root must be an object");
    FingerprintManifest manifest;
    manifest.schema_version = json.at("schema_version").get<int32_t>();
    manifest.status = json.at("status").get<std::string>();
    manifest.index_generation = json.at("index_generation").get<uint64_t>();
    manifest.checksum = json.at("checksum").get<std::string>();
    const auto& embedding = json.at("embedding");
    manifest.embedding.model_id = embedding.at("model_id").get<std::string>();
    manifest.embedding.model_version = embedding.at("model_version").get<std::string>();
    manifest.embedding.dimension = embedding.at("dimension").get<int32_t>();
    manifest.embedding.pooling = embedding.at("pooling").get<std::string>();
    manifest.embedding.normalize = embedding.at("normalize").get<bool>();
    manifest.embedding.preprocessing_version = embedding.at("preprocessing_version").get<std::string>();
    manifest.embedding.document_prompt_template = embedding.value("document_prompt_template", "");
    manifest.embedding.empty_title_fallback = embedding.value("empty_title_fallback", "none");
    manifest.embedding.mrl_dimension = embedding.value("mrl_dimension", 0);
    manifest.embedding_hash = embedding.at("fingerprint").get<std::string>();
    const auto& config = json.at("index_config");
    if (!parse_vector_precision(config.at("precision").get<std::string>(), manifest.precision) ||
        !parse_distance_metric(config.at("metric").get<std::string>(), manifest.metric)) {
        throw std::runtime_error("unknown precision or distance metric");
    }
    if (config.contains("sectors")) manifest.sectors = config.at("sectors").get<std::vector<std::string>>();
    else manifest.sectors = config.at("groups").get<std::vector<std::string>>();
    std::sort(manifest.sectors.begin(), manifest.sectors.end());
    if (manifest.schema_version != 1 || manifest.index_generation == 0 ||
        manifest.embedding.dimension < 0 || manifest.embedding.mrl_dimension < 0 ||
        (manifest.status != "ready" && manifest.status != "rebuilding")) {
        throw std::runtime_error("invalid manifest values");
    }
    return manifest;
}

} // namespace

FingerprintGuard::FingerprintGuard(std::string storage_dir, std::string search_index_subdir)
    : storage_dir_(std::move(storage_dir)),
      search_index_subdir_(search_index_subdir.empty() ? "search_index" : std::move(search_index_subdir)) {}

std::string FingerprintGuard::manifest_path() const {
    return (fs::path(storage_dir_) / "embedding_fingerprint.json").string();
}

std::string FingerprintGuard::search_index_dir() const {
    return (fs::path(storage_dir_) / search_index_subdir_).string();
}

std::string FingerprintGuard::compute_fnv1a64_hex(const std::string& data) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char byte : data) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "fnv1a64:" << std::hex << std::setw(16) << std::setfill('0') << hash;
    return out.str();
}

std::string FingerprintGuard::short_space_hash(const EmbeddingIdentityInfo& identity,
                                              VectorPrecision precision,
                                              DistanceMetric metric) {
    const std::string full = compute_fnv1a64_hex(identity.canonical_string() + "|" +
        vector_precision_name(precision) + "|" + distance_metric_name(metric));
    return full.substr(full.find(':') + 1, 12);
}

std::string FingerprintGuard::compute_manifest_checksum(const FingerprintManifest& manifest) {
    return compute_fnv1a64_hex(canonical_manifest_data(manifest));
}

FingerprintManifest FingerprintGuard::build_expected(const EmbeddingIdentityInfo& identity,
                                                      VectorPrecision precision,
                                                      DistanceMetric metric,
                                                      std::vector<std::string> searchable_sectors,
                                                      uint64_t generation,
                                                      const std::string& status) {
    std::sort(searchable_sectors.begin(), searchable_sectors.end());
    searchable_sectors.erase(std::unique(searchable_sectors.begin(), searchable_sectors.end()), searchable_sectors.end());
    FingerprintManifest manifest;
    manifest.status = status;
    manifest.index_generation = generation;
    manifest.embedding = identity;
    manifest.embedding_hash = compute_fnv1a64_hex(identity.canonical_string());
    manifest.precision = precision;
    manifest.metric = metric;
    manifest.sectors = std::move(searchable_sectors);
    manifest.checksum = compute_manifest_checksum(manifest);
    return manifest;
}

bool FingerprintGuard::has_any_vector_index_files() const {
    std::error_code ec;
    const fs::path dir(search_index_dir());
    if (!fs::is_directory(dir, ec)) return false;
    fs::directory_iterator it(dir, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (it->path().filename() == "lexical_index.sqlite") continue;
        return true;
    }
    return false;
}

FingerprintCheckResult FingerprintGuard::verify(const FingerprintManifest& expected) const {
    FingerprintCheckResult result;
    std::error_code ec;
    const fs::path path(manifest_path());
    if (!fs::is_regular_file(path, ec)) {
        result.state = has_any_vector_index_files() ? FingerprintCheckState::MissingOrCorrupted
                                                    : FingerprintCheckState::FreshDirectory;
        result.detail = result.state == FingerprintCheckState::FreshDirectory
            ? "No manifest or vector index exists" : "Manifest missing while vector index files exist";
        return result;
    }
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("manifest cannot be opened");
        FingerprintManifest existing = parse_manifest(Json::parse(input));
        result.existing = existing;
        if (existing.embedding_hash != compute_fnv1a64_hex(existing.embedding.canonical_string()) ||
            existing.checksum != compute_manifest_checksum(existing)) {
            result.state = FingerprintCheckState::MissingOrCorrupted;
            result.detail = "Manifest checksum or embedding fingerprint mismatch";
            return result;
        }
        if (existing.status != "ready") {
            result.state = FingerprintCheckState::InterruptedRebuild;
            result.detail = "Manifest records an incomplete rebuild";
            return result;
        }
        if (existing.embedding.canonical_string() != expected.embedding.canonical_string()) {
            result.state = FingerprintCheckState::Mismatch;
            if (existing.embedding.document_prompt_template != expected.embedding.document_prompt_template)
                result.detail = "document_prompt_template changed";
            else if (existing.embedding.mrl_dimension != expected.embedding.mrl_dimension)
                result.detail = "mrl_dimension changed";
            else result.detail = "embedding identity changed";
        } else if (existing.precision != expected.precision || existing.metric != expected.metric ||
                   existing.sectors != expected.sectors) {
            result.state = FingerprintCheckState::Mismatch;
            result.detail = "vector index configuration changed";
        } else {
            result.state = FingerprintCheckState::Matched;
            result.detail = "OK";
        }
        return result;
    } catch (const std::exception& error) {
        result.state = FingerprintCheckState::MissingOrCorrupted;
        result.detail = std::string("Cannot parse fingerprint manifest: ") + error.what();
        return result;
    }
}

Result<void> FingerprintGuard::write_atomic(const FingerprintManifest& input_manifest) const {
    FingerprintManifest manifest = input_manifest;
    std::sort(manifest.sectors.begin(), manifest.sectors.end());
    manifest.sectors.erase(std::unique(manifest.sectors.begin(), manifest.sectors.end()), manifest.sectors.end());
    if (manifest.schema_version != 1 || manifest.index_generation == 0 ||
        manifest.embedding.dimension < 0 || manifest.embedding.mrl_dimension < 0 ||
        (manifest.status != "ready" && manifest.status != "rebuilding")) {
        return Result<void>::error(MemoriaStatus::ErrorInvalidConfig, "Invalid fingerprint manifest");
    }
    manifest.embedding_hash = compute_fnv1a64_hex(manifest.embedding.canonical_string());
    manifest.checksum = compute_manifest_checksum(manifest);
    std::error_code ec;
    fs::create_directories(storage_dir_, ec);
    if (ec) return Result<void>::error(MemoriaStatus::ErrorStorageIo, ec.message());
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path target(manifest_path());
    const fs::path temporary(target.string() + ".tmp." + std::to_string(stamp));
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return Result<void>::error(MemoriaStatus::ErrorStorageIo, "Cannot create temporary manifest");
        output << manifest_to_json(manifest).dump(2) << '\n';
        output.flush();
        if (!output) {
            output.close();
            fs::remove(temporary, ec);
            return Result<void>::error(MemoriaStatus::ErrorStorageIo, "Cannot write temporary manifest");
        }
    }
#if defined(__unix__) || defined(__APPLE__)
    const int fd = ::open(temporary.c_str(), O_RDONLY);
    if (fd < 0 || ::fsync(fd) != 0) {
        if (fd >= 0) ::close(fd);
        fs::remove(temporary, ec);
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, "Cannot fsync temporary manifest");
    }
    ::close(fd);
#endif
    fs::rename(temporary, target, ec);
    if (ec) {
        fs::remove(temporary, ec);
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, "Cannot atomically replace manifest");
    }
#if defined(__unix__) || defined(__APPLE__)
    const int dir_fd = ::open(fs::path(storage_dir_).c_str(), O_RDONLY | O_DIRECTORY);
    if (dir_fd >= 0) { (void)::fsync(dir_fd); ::close(dir_fd); }
#endif
    return Result<void>::success();
}

Result<void> FingerprintGuard::begin_rebuild(const FingerprintManifest& target, uint64_t next_generation) const {
    if (next_generation == 0) return Result<void>::error(MemoriaStatus::ErrorInvalidConfig, "generation must be positive");
    FingerprintManifest rebuilding = target;
    rebuilding.status = "rebuilding";
    rebuilding.index_generation = next_generation;
    return write_atomic(rebuilding);
}

Result<void> FingerprintGuard::finish_rebuild(const FingerprintManifest& target, uint64_t generation) const {
    if (generation == 0) return Result<void>::error(MemoriaStatus::ErrorInvalidConfig, "generation must be positive");
    FingerprintManifest ready = target;
    ready.status = "ready";
    ready.index_generation = generation;
    return write_atomic(ready);
}

} // namespace simulacrum::memoria
