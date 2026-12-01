#include "cache/prompt_cache_manager.hpp"
#include "config/json_parser.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace simulacrum::engine {

namespace {
std::mutex g_mtx;

constexpr uint32_t kCacheVersion = 2;
constexpr char     kMagicBytes[4] = {'S', 'M', 'C', 'C'}; // Simulacrum Model Cache
constexpr uint64_t kMaxCacheStateBytes = 2048ull * 1024ull * 1024ull; // 2 GB max KV
constexpr uint64_t kMaxCacheTokens = 16ull * 1024ull * 1024ull;
constexpr uint64_t kMaxCacheJsonBytes = 10ull * 1024ull * 1024ull;   // 10 MB max metadata

#pragma pack(push, 1)
struct CacheContainerHeader {
    char     magic[4];       // "LSMC"
    uint32_t version;        // format version
    uint64_t json_size;      // ukuran metadata JSON (byte)
    uint64_t state_size;     // ukuran payload KV (byte)
};
#pragma pack(pop)

uint64_t checksum(const std::vector<int32_t>& tokens, const std::vector<uint8_t>& state) {
    uint64_t hash = 14695981039346656037ull;
    auto add = [&hash](const uint8_t* bytes, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    if (!tokens.empty()) add(reinterpret_cast<const uint8_t*>(tokens.data()), tokens.size() * sizeof(int32_t));
    if (!state.empty()) add(state.data(), state.size());
    return hash;
}

std::string checksum_hex(uint64_t hash) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << hash;
    return out.str();
}

std::string json_escape(const std::string& value) {
    std::ostringstream out;
    for (unsigned char c : value) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (c < 0x20) {
                    out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<unsigned int>(c) << std::dec;
                } else out << static_cast<char>(c);
        }
    }
    return out.str();
}

bool metadata_matches(const json::Value::Object& obj, const PersistentCacheMetadata& expected) {
    const auto* version = json::find(obj, "version");
    const auto* session = json::find(obj, "session_id");
    const auto* model = json::find(obj, "model_path");
    const auto* model_size = json::find(obj, "model_size");
    const auto* model_mtime = json::find(obj, "model_mtime");
    const auto* system = json::find(obj, "system_prompt");
    const auto* chat_template = json::find(obj, "chat_template");
    const auto* thinking = json::find(obj, "thinking_mode");
    const auto* reasoning = json::find(obj, "reasoning_format");
    const auto* context_size = json::find(obj, "context_size");
    const auto* type_k = json::find(obj, "type_k");
    const auto* type_v = json::find(obj, "type_v");
    const auto* flash_attn = json::find(obj, "flash_attn");
    const auto* anchor_turn = json::find(obj, "anchor_turn");

    // 1. Validasi versi dan sesi
    if (!version || !version->is_number() || version->as_number() != kCacheVersion ||
        !session || !session->is_string() || session->as_string() != expected.session_id) {
        return false;
    }

    // 2. Validasi file model (path, ukuran, mtime)
    if (!model || !model->is_string() || model->as_string() != expected.model_path ||
        !model_size || !model_size->is_number() || model_size->as_number() != static_cast<double>(expected.model_size) ||
        !model_mtime || !model_mtime->is_number() || model_mtime->as_number() != static_cast<double>(expected.model_mtime)) {
        return false;
    }

    // 3. Validasi prompt, template, dan format reasoning
    if (!system || !system->is_string() || system->as_string() != expected.system_prompt ||
        !chat_template || !chat_template->is_string() || chat_template->as_string() != expected.chat_template ||
        !thinking || !thinking->is_string() || thinking->as_string() != expected.thinking_mode) {
        return false;
    }
    if (!reasoning || !reasoning->is_string() || reasoning->as_string() != expected.reasoning_format) {
        return false;
    }

    // 4. Validasi arsitektur KV cache (mencegah mismatch memori/segfault)
    if (!context_size || !context_size->is_number() || context_size->as_number() != expected.context_size) return false;
    if (!type_k || !type_k->is_number() || static_cast<int32_t>(type_k->as_number()) != expected.type_k) return false;
    if (!type_v || !type_v->is_number() || static_cast<int32_t>(type_v->as_number()) != expected.type_v) return false;
    if (!flash_attn || !flash_attn->is_string() || flash_attn->as_string() != expected.flash_attn) return false;
    if (!anchor_turn || !anchor_turn->is_number() || anchor_turn->as_number() != expected.anchor_turn) return false;

    return true;
}
}

PromptCacheManager& PromptCacheManager::instance() {
    static PromptCacheManager inst;
    return inst;
}

bool PromptCacheManager::has(const CacheKey& key) const {
    std::lock_guard<std::mutex> l(g_mtx);
    std::string k = key.model_path + "::" + key.prompt_prefix;
    return store_.count(k) > 0;
}

bool PromptCacheManager::save(const CacheKey& key, const std::vector<uint8_t>& state) {
    std::lock_guard<std::mutex> l(g_mtx);
    std::string k = key.model_path + "::" + key.prompt_prefix;
    store_[k] = state;
    return true;
}

bool PromptCacheManager::restore(const CacheKey& key, std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> l(g_mtx);
    std::string k = key.model_path + "::" + key.prompt_prefix;
    auto it = store_.find(k);
    if (it == store_.end()) return false;
    out = it->second;
    return true;
}

void PromptCacheManager::clear() {
    std::lock_guard<std::mutex> l(g_mtx);
    store_.clear();
}

bool PromptCacheManager::load_persistent(const std::string& cache_file_path,
                                         const PersistentCacheMetadata& metadata,
                                         const std::vector<int32_t>& expected_tokens,
                                         PersistentCacheEntry& out) const {
    if (cache_file_path.empty() || !std::filesystem::is_regular_file(cache_file_path)) {
        return false;
    }

    std::ifstream file(cache_file_path, std::ios::binary);
    if (!file) return false;

    // 1. Header kontainer tunggal
    CacheContainerHeader header;
    if (!file.read(reinterpret_cast<char*>(&header), sizeof(header))) return false;

    // 2. Verifikasi magic dan versi format
    if (std::memcmp(header.magic, kMagicBytes, sizeof(kMagicBytes)) != 0 ||
        header.version != kCacheVersion) {
        return false;
    }
    if (header.json_size == 0 || header.json_size > kMaxCacheJsonBytes ||
        header.state_size == 0 || header.state_size > kMaxCacheStateBytes) {
        return false;
    }

    // 3. Metadata JSON
    std::string json_str(static_cast<size_t>(header.json_size), '\0');
    if (!file.read(&json_str[0], static_cast<std::streamsize>(header.json_size))) return false;

    json::Value parsed;
    try {
        parsed = json::parse_file(json_str);
        if (!metadata_matches(json::as_object(parsed, "cache metadata"), metadata)) return false;
    } catch (...) {
        return false;
    }

    const auto& obj = parsed.as_object();
    const auto* token_value = json::find(obj, "prefix_tokens");
    const auto* state_checksum_value = json::find(obj, "kv_state_checksum");
    if (!token_value || !token_value->is_array() ||
        !state_checksum_value || !state_checksum_value->is_string() ||
        token_value->as_array().size() != expected_tokens.size() ||
        expected_tokens.size() > kMaxCacheTokens) {
        return false;
    }

    PersistentCacheEntry entry;
    entry.tokens.reserve(token_value->as_array().size());
    for (const auto& token : token_value->as_array()) {
        if (!token.is_number() || std::floor(token.as_number()) != token.as_number() ||
            token.as_number() < std::numeric_limits<int32_t>::min() ||
            token.as_number() > std::numeric_limits<int32_t>::max()) return false;
        entry.tokens.push_back(static_cast<int32_t>(token.as_number()));
    }
    if (entry.tokens != expected_tokens) return false;

    // 4. Payload biner KV
    entry.state.resize(static_cast<size_t>(header.state_size));
    if (!file.read(reinterpret_cast<char*>(entry.state.data()),
                   static_cast<std::streamsize>(entry.state.size()))) {
        return false;
    }
    if (file.peek() != std::char_traits<char>::eof()) return false;

    // 5. Verifikasi checksum integritas
    if (checksum_hex(checksum(entry.tokens, entry.state)) != state_checksum_value->as_string()) {
        return false;
    }

    out = std::move(entry);
    return true;
}

void PromptCacheManager::save_persistent(const std::string& cache_file_path,
                                         const PersistentCacheMetadata& metadata,
                                         const PersistentCacheEntry& entry) const {
    if (cache_file_path.empty()) throw std::runtime_error("cache file path is empty");
    if (entry.tokens.size() > kMaxCacheTokens ||
        entry.state.empty() || entry.state.size() > kMaxCacheStateBytes) {
        throw std::runtime_error("persistent cache entry exceeds supported size");
    }

    const std::filesystem::path target_path(cache_file_path);
    std::error_code ec;
    if (!target_path.parent_path().empty()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create cache directory: " + ec.message());
    }

    // Metadata JSON (header file)
    std::ostringstream json_out;
    json_out << "{\n"
        << "  \"version\": " << kCacheVersion << ",\n"
        << "  \"session_id\": \"" << json_escape(metadata.session_id) << "\",\n"
        << "  \"model_path\": \"" << json_escape(metadata.model_path) << "\",\n"
        << "  \"model_size\": " << metadata.model_size << ",\n"
        << "  \"model_mtime\": " << metadata.model_mtime << ",\n"
        << "  \"system_prompt\": \"" << json_escape(metadata.system_prompt) << "\",\n"
        << "  \"chat_template\": \"" << json_escape(metadata.chat_template) << "\",\n"
        << "  \"thinking_mode\": \"" << json_escape(metadata.thinking_mode) << "\",\n"
        << "  \"reasoning_format\": \"" << json_escape(metadata.reasoning_format) << "\",\n"
        << "  \"context_size\": " << metadata.context_size << ",\n"
        << "  \"type_k\": " << metadata.type_k << ",\n"
        << "  \"type_v\": " << metadata.type_v << ",\n"
        << "  \"flash_attn\": \"" << json_escape(metadata.flash_attn) << "\",\n"
        << "  \"anchor_turn\": " << metadata.anchor_turn << ",\n"
        << "  \"kv_state_checksum\": \"" << checksum_hex(checksum(entry.tokens, entry.state)) << "\",\n"
        << "  \"prefix_tokens\": [";
    for (size_t i = 0; i < entry.tokens.size(); ++i) {
        if (i) json_out << ", ";
        json_out << entry.tokens[i];
    }
    json_out << "]\n}\n";

    const std::string json_str = json_out.str();
    if (json_str.size() > kMaxCacheJsonBytes) {
        throw std::runtime_error("persistent cache metadata exceeds supported size");
    }

    CacheContainerHeader header;
    std::memcpy(header.magic, kMagicBytes, sizeof(kMagicBytes));
    header.version = kCacheVersion;
    header.json_size = json_str.size();
    header.state_size = entry.state.size();

    // Atomic write: tulis ke file sementara lalu rename.
    const auto suffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto temp_path = target_path.string() + ".tmp." + suffix;

    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot create temporary cache file: " + temp_path);

    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(json_str.data(), static_cast<std::streamsize>(json_str.size()));
    out.write(reinterpret_cast<const char*>(entry.state.data()),
              static_cast<std::streamsize>(entry.state.size()));
    out.flush();
    if (!out) {
        out.close();
        std::filesystem::remove(temp_path, ec);
        throw std::runtime_error("failed to write cache container: " + temp_path);
    }
    out.close();

    std::filesystem::rename(temp_path, target_path, ec);
    if (ec) {
        std::filesystem::remove(temp_path, ec);
        throw std::runtime_error("cannot replace cache file: " + ec.message());
    }
}

} // namespace simulacrum::engine
