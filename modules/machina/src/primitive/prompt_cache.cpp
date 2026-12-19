#include "primitive/prompt_cache.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace simulacrum::machina {
namespace {
using Json = nlohmann::json;
constexpr uint32_t kCacheVersion = 2;
constexpr char kMagicBytes[4] = {'S', 'M', 'C', 'C'};
constexpr uint64_t kMaxCacheStateBytes = 2048ull * 1024ull * 1024ull;
constexpr uint64_t kMaxCacheTokens = 16ull * 1024ull * 1024ull;
constexpr uint64_t kMaxCacheJsonBytes = 10ull * 1024ull * 1024ull;
#pragma pack(push, 1)
struct CacheContainerHeader { char magic[4]; uint32_t version; uint64_t json_size; uint64_t state_size; };
#pragma pack(pop)

uint64_t checksum(const std::vector<int32_t>& tokens, const std::vector<uint8_t>& state) noexcept {
    uint64_t hash = 14695981039346656037ull;
    const auto add = [&hash](const uint8_t* bytes, size_t size) {
        for (size_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 1099511628211ull; }
    };
    if (!tokens.empty()) add(reinterpret_cast<const uint8_t*>(tokens.data()), tokens.size() * sizeof(int32_t));
    if (!state.empty()) add(state.data(), state.size());
    return hash;
}
std::string checksum_hex(uint64_t value) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << value;
    return out.str();
}
bool metadata_matches(const Json& obj, const PersistentCacheMetadata& expected) {
    if (!obj.is_object()) return false;
    const auto eq_str = [&obj](const char* key, const std::string& value) {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_string() && it->get<std::string>() == value;
    };
    const auto eq_u64 = [&obj](const char* key, uint64_t value) {
        const auto it = obj.find(key);
        if (it == obj.end() || (!it->is_number_unsigned() && !it->is_number_integer())) return false;
        try { return it->get<uint64_t>() == value; } catch (...) { return false; }
    };
    const auto eq_i64 = [&obj](const char* key, int64_t value) {
        const auto it = obj.find(key);
        if (it == obj.end() || (!it->is_number_integer() && !it->is_number_unsigned())) return false;
        try { return it->get<int64_t>() == value; } catch (...) { return false; }
    };
    return eq_u64("version", kCacheVersion) && eq_str("session_id", expected.session_id) &&
        eq_str("model_path", expected.model_path) && eq_u64("model_size", expected.model_size) &&
        eq_i64("model_mtime", expected.model_mtime) && eq_str("system_prompt", expected.system_prompt) &&
        eq_str("chat_template", expected.chat_template) && eq_str("thinking_mode", expected.thinking_mode) &&
        eq_str("reasoning_format", expected.reasoning_format) && eq_u64("context_size", expected.context_size) &&
        eq_i64("type_k", expected.type_k) && eq_i64("type_v", expected.type_v) &&
        eq_str("flash_attn", expected.flash_attn) && eq_u64("anchor_turn", expected.anchor_turn);
}
} // namespace

bool PromptCache::load(const std::string& path, const PersistentCacheMetadata& expected,
                       const std::vector<int32_t>& expected_tokens, PersistentCacheEntry& out) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec ||
        expected_tokens.size() > kMaxCacheTokens) return false;
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    CacheContainerHeader header{};
    if (!file.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
        std::memcmp(header.magic, kMagicBytes, sizeof(kMagicBytes)) != 0 || header.version != kCacheVersion ||
        header.json_size == 0 || header.json_size > kMaxCacheJsonBytes ||
        header.state_size == 0 || header.state_size > kMaxCacheStateBytes ||
        header.json_size > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max()) ||
        header.state_size > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) return false;
    std::string json_text(static_cast<size_t>(header.json_size), '\0');
    if (!file.read(json_text.data(), static_cast<std::streamsize>(json_text.size()))) return false;
    Json parsed;
    try { parsed = Json::parse(json_text); } catch (...) { return false; }
    if (!metadata_matches(parsed, expected)) return false;
    const auto tokens_it = parsed.find("prefix_tokens");
    const auto checksum_it = parsed.find("kv_state_checksum");
    if (tokens_it == parsed.end() || !tokens_it->is_array() || checksum_it == parsed.end() ||
        !checksum_it->is_string() || tokens_it->size() != expected_tokens.size() ||
        tokens_it->size() > kMaxCacheTokens) return false;
    PersistentCacheEntry entry;
    entry.tokens.reserve(tokens_it->size());
    for (const auto& token : *tokens_it) {
        if (!token.is_number_integer() && !token.is_number_unsigned()) return false;
        int64_t value = 0;
        try { value = token.get<int64_t>(); } catch (...) { return false; }
        if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max()) return false;
        entry.tokens.push_back(static_cast<int32_t>(value));
    }
    if (entry.tokens != expected_tokens) return false;
    entry.state.resize(static_cast<size_t>(header.state_size));
    if (!file.read(reinterpret_cast<char*>(entry.state.data()), static_cast<std::streamsize>(entry.state.size())) ||
        file.peek() != std::char_traits<char>::eof()) return false;
    if (checksum_hex(checksum(entry.tokens, entry.state)) != checksum_it->get<std::string>()) return false;
    out = std::move(entry);
    return true;
}

void PromptCache::save(const std::string& path, const PersistentCacheMetadata& metadata,
                       const PersistentCacheEntry& entry) {
    if (path.empty()) throw std::runtime_error("cache file path is empty");
    if (entry.tokens.size() > kMaxCacheTokens || entry.state.empty() || entry.state.size() > kMaxCacheStateBytes)
        throw std::runtime_error("persistent cache entry exceeds supported size");
    const std::filesystem::path target(path);
    std::error_code ec;
    if (!target.parent_path().empty()) {
        std::filesystem::create_directories(target.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create cache directory: " + ec.message());
    }
    Json json = {{"version", kCacheVersion}, {"session_id", metadata.session_id},
        {"model_path", metadata.model_path}, {"model_size", metadata.model_size},
        {"model_mtime", metadata.model_mtime}, {"system_prompt", metadata.system_prompt},
        {"chat_template", metadata.chat_template}, {"thinking_mode", metadata.thinking_mode},
        {"reasoning_format", metadata.reasoning_format}, {"context_size", metadata.context_size},
        {"type_k", metadata.type_k}, {"type_v", metadata.type_v}, {"flash_attn", metadata.flash_attn},
        {"anchor_turn", metadata.anchor_turn}, {"kv_state_checksum", checksum_hex(checksum(entry.tokens, entry.state))},
        {"prefix_tokens", entry.tokens}};
    const std::string json_text = json.dump();
    if (json_text.size() > kMaxCacheJsonBytes) throw std::runtime_error("persistent cache metadata exceeds supported size");
    CacheContainerHeader header{};
    std::memcpy(header.magic, kMagicBytes, sizeof(kMagicBytes));
    header.version = kCacheVersion;
    header.json_size = json_text.size();
    header.state_size = entry.state.size();
    const auto suffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string temp_path = target.string() + ".tmp." + suffix;
    std::ofstream file(temp_path, std::ios::binary | std::ios::trunc);
    if (!file) throw std::runtime_error("cannot create temporary cache file: " + temp_path);
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(json_text.data(), static_cast<std::streamsize>(json_text.size()));
    file.write(reinterpret_cast<const char*>(entry.state.data()), static_cast<std::streamsize>(entry.state.size()));
    file.flush();
    if (!file) {
        file.close(); std::filesystem::remove(temp_path, ec);
        throw std::runtime_error("failed to write cache container: " + temp_path);
    }
    file.close();
    std::filesystem::rename(temp_path, target, ec);
    if (ec) {
        const std::string message = ec.message();
        std::error_code remove_ec;
        std::filesystem::remove(temp_path, remove_ec);
        throw std::runtime_error("cannot replace cache file: " + message);
    }
}

} // namespace simulacrum::machina
