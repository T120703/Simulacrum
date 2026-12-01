// modules/llama-runtime/src/cache/cache_manager.cpp
#include "cache/cache_manager.hpp"
#include "cache/cache_format.hpp"
#include <fstream>
#include <algorithm>
#include <chrono>
#include <system_error>
#include <iostream>

namespace agent::cache {

// =============================================================================
// CONSTRUCTOR
// =============================================================================
PromptCacheManager::PromptCacheManager(const CacheConfig& cfg)
    : cache_cfg_(cfg), cache_dir_(cfg.default_cache_dir) {
    std::error_code ec;
    std::filesystem::create_directories(cache_dir_, ec);
}

// =============================================================================
// HASH TOOLS SCHEMA (FNV-1a)
// =============================================================================
std::string PromptCacheManager::hash_tools_schema(const std::vector<common_chat_tool>& tools) {
    if (tools.empty()) return "";
    uint64_t hash = 14695981039346656037ull;
    auto add_str = [&](const std::string& s) {
        for (unsigned char c : s) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0xff;
        hash *= 1099511628211ull;
    };
    for (const auto& t : tools) {
        add_str(t.name);
        add_str(t.description);
        add_str(t.parameters);
    }
    return hash_to_hex(hash);
}

// =============================================================================
// CACHE FILE PATH
// =============================================================================
std::string PromptCacheManager::get_cache_file_path(
        const std::string& context_name,
        const std::string& schema_key) const {
    std::string filename = context_name;
    if (!schema_key.empty()) {
        filename += "-" + schema_key;
    }
    filename += ".bin";
    return (cache_dir_ / filename).string();
}

// =============================================================================
// DETECT STATIC PREFIX — OVERLOAD LAMA (3 argumen, backward compatible)
// =============================================================================
std::vector<llama_token> PromptCacheManager::detect_static_prefix(
        agent::runtime::ExecutionContext& ctx,
        const common_chat_msg& system_message,
        const std::vector<common_chat_tool>& tools) {
    // Delegasi ke overload baru dengan ChatTemplateConfig default
    agent::runtime::ChatTemplateConfig default_tmpl{};
    return detect_static_prefix(ctx, system_message, tools, default_tmpl);
}

// =============================================================================
// DETECT STATIC PREFIX — OVERLOAD BARU (4 argumen, dengan tmpl_cfg)
// =============================================================================
std::vector<llama_token> PromptCacheManager::detect_static_prefix(
        agent::runtime::ExecutionContext& ctx,
        const common_chat_msg& system_message,
        const std::vector<common_chat_tool>& tools,
        const agent::runtime::ChatTemplateConfig& tmpl_cfg) {
    // ✅ FIX: tambahkan {} untuk content_parts (field ke-3) agar tidak warning
    common_chat_msg user_a{"user", "SYSTEM_SENTINEL_ALPHA_8B74E19D", {}};
    common_chat_msg user_b{"user", "SYSTEM_SENTINEL_BETA_31C6A2F0",   {}};

    auto model = ctx.model();

    // ✅ KUNCI: pakai tmpl_cfg dari caller (bukan default)
    common_chat_params params_a = model->apply_template(
        {system_message, user_a}, tools, tmpl_cfg, /*add_generation_prompt=*/false);
    common_chat_params params_b = model->apply_template(
        {system_message, user_b}, tools, tmpl_cfg, /*add_generation_prompt=*/false);

    const std::string prompt_a = params_a.prompt.str();
    const std::string prompt_b = params_b.prompt.str();

    size_t sentinel_pos_a = prompt_a.find(user_a.content);
    size_t sentinel_pos_b = prompt_b.find(user_b.content);
    if (sentinel_pos_a == std::string::npos || sentinel_pos_b == std::string::npos) {
        return {};
    }

    // Cari prefix stabil: karakter yang sama di kedua prompt sampai posisi sentinel
    size_t stable_len = 0;
    size_t max_common = std::min(sentinel_pos_a, sentinel_pos_b);
    while (stable_len < max_common &&
           stable_len < prompt_a.size() &&
           stable_len < prompt_b.size() &&
           prompt_a[stable_len] == prompt_b[stable_len]) {
        stable_len++;
    }

    std::string static_prefix = prompt_a.substr(0, stable_len);
    return model->tokenize(static_prefix, false);
}

// =============================================================================
// apply() — OVERLOAD LAMA (backward compatible)
// =============================================================================
CacheResult PromptCacheManager::apply(agent::runtime::ExecutionContext& ctx,
                                      const std::string& system_prompt,
                                      const std::string& context_name) {
    common_chat_msg msg;
    msg.role    = "system";
    msg.content = system_prompt;
    return apply(ctx, msg, {}, context_name);
}

CacheResult PromptCacheManager::apply(agent::runtime::ExecutionContext& ctx,
                                      const common_chat_msg& system_message,
                                      const std::vector<common_chat_tool>& tools,
                                      const std::string& context_name) {
    auto t0 = std::chrono::steady_clock::now();
    CacheResult result;
    std::string schema_key = hash_tools_schema(tools);
    CacheStatus status;

    bool ok = setup_prefix_cache(ctx, context_name, system_message,
                                 tools, schema_key, &status);

    auto t1 = std::chrono::steady_clock::now();
    result.success    = ok;
    result.is_hit     = status.loaded_from_disk || status.loaded_from_memory;
    result.tokens     = status.prefix_tokens;
    result.bytes      = status.state_bytes;
    result.source     = status.loaded_from_memory ? "RAM"
                      : (status.loaded_from_disk  ? "DISK" : "PREFILL");
    result.message    = status.note;
    result.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return result;
}

// =============================================================================
// apply() — OVERLOAD BARU (dengan ChatTemplateConfig)
// =============================================================================
CacheResult PromptCacheManager::apply(agent::runtime::ExecutionContext& ctx,
                                      const std::string& system_prompt,
                                      const agent::runtime::ChatTemplateConfig& tmpl_cfg,
                                      const std::string& context_name) {
    common_chat_msg msg;
    msg.role    = "system";
    msg.content = system_prompt;
    return apply(ctx, msg, {}, tmpl_cfg, context_name);
}

CacheResult PromptCacheManager::apply(agent::runtime::ExecutionContext& ctx,
                                      const common_chat_msg& system_message,
                                      const std::vector<common_chat_tool>& tools,
                                      const agent::runtime::ChatTemplateConfig& tmpl_cfg,
                                      const std::string& context_name) {
    auto t0 = std::chrono::steady_clock::now();
    CacheResult result;
    std::string schema_key = hash_tools_schema(tools);
    CacheStatus status;

    bool ok = setup_prefix_cache(ctx, context_name, system_message,
                                 tools, tmpl_cfg, schema_key, &status);

    auto t1 = std::chrono::steady_clock::now();
    result.success    = ok;
    result.is_hit     = status.loaded_from_disk || status.loaded_from_memory;
    result.tokens     = status.prefix_tokens;
    result.bytes      = status.state_bytes;
    result.source     = status.loaded_from_memory ? "RAM"
                      : (status.loaded_from_disk  ? "DISK" : "PREFILL");
    result.message    = status.note;
    result.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return result;
}

// =============================================================================
// setup_prefix_cache() — OVERLOAD LAMA (backward compatible)
// =============================================================================
bool PromptCacheManager::setup_prefix_cache(
        agent::runtime::ExecutionContext& ctx,
        const std::string& context_name,
        const common_chat_msg& system_message,
        const std::vector<common_chat_tool>& tools,
        const std::string& schema_key,
        CacheStatus* status_out) {
    // Delegasi ke overload baru dengan ChatTemplateConfig default
    agent::runtime::ChatTemplateConfig default_tmpl{};
    return setup_prefix_cache(ctx, context_name, system_message,
                              tools, default_tmpl, schema_key, status_out);
}

// =============================================================================
// setup_prefix_cache() — OVERLOAD BARU (dengan ChatTemplateConfig)
// =============================================================================
bool PromptCacheManager::setup_prefix_cache(
        agent::runtime::ExecutionContext& ctx,
        const std::string& context_name,
        const common_chat_msg& system_message,
        const std::vector<common_chat_tool>& tools,
        const agent::runtime::ChatTemplateConfig& tmpl_cfg,
        const std::string& schema_key,
        CacheStatus* status_out) {
    CacheStatus status;

    // ✅ KUNCI: identity cache include signature tmpl_cfg
    // → kalau user ganti enable_thinking atau reasoning_format, cache otomatis invalid
    std::string cache_identity = context_name + ":" + schema_key +
        ":tmpl=" + (tmpl_cfg.enable_thinking ? "think" : "nothink") +
        ":" + tmpl_cfg.reasoning_format;

    std::string cache_path = get_cache_file_path(context_name, schema_key);
    status.cache_path = cache_path;

    // 1. Deteksi token prefix statis (pakai overload baru dengan tmpl_cfg)
    std::vector<llama_token> prefix_tokens =
        detect_static_prefix(ctx, system_message, tools, tmpl_cfg);

    if (prefix_tokens.empty()) {
        if (status_out) status_out->note = "Gagal mendeteksi prefix statis";
        return false;
    }
    status.prefix_tokens = prefix_tokens.size();

    // 2. Cek cache di MEMORI (RAM)
    if (current_identity_ == cache_identity &&
        !cached_state_.empty() &&
        cached_tokens_ == prefix_tokens) {
        ctx.clear_kv();
        size_t restored = ctx.restore_state(cached_state_.data(), cached_state_.size());
        if (restored > 0) {
            ctx.append_past_tokens(cached_tokens_);
            status.loaded_from_memory = true;
            status.state_bytes = cached_state_.size();
            status.note = "Restored from RAM (" +
                          std::to_string(prefix_tokens.size()) + " tokens)";
            if (status_out) *status_out = status;
            return true;
        }
    }

    // 3. Cek cache di DISK (.bin)
    if (std::filesystem::exists(cache_path)) {
        if (load_from_disk(ctx, context_name, cache_path, prefix_tokens)) {
            current_identity_ = cache_identity;
            current_file_path_ = cache_path;
            status.loaded_from_disk = true;
            status.state_bytes = cached_state_.size();
            status.note = "Restored from Disk: " + cache_path;
            if (status_out) *status_out = status;
            return true;
        }
    }

    // 4. Cache MISS → prefill baru dari awal
    ctx.clear_kv();
    if (!ctx.decode_tokens(prefix_tokens, 0)) {
        if (status_out) status_out->note = "Gagal melakukan prefill prefix";
        return false;
    }

    size_t state_size = ctx.get_state_size();
    if (state_size == 0 || state_size > cache_cfg_.max_state_bytes) {
        ctx.clear_kv();
        return false;
    }

    cached_state_.resize(state_size);
    size_t saved = ctx.save_state(cached_state_.data(), cached_state_.size());
    if (saved != state_size) {
        clear_memory();
        ctx.clear_kv();
        return false;
    }

    cached_tokens_      = prefix_tokens;
    current_identity_   = cache_identity;
    current_file_path_  = cache_path;
    save_to_disk(ctx, context_name, cache_path);

    status.newly_prefilled = true;
    status.state_bytes     = state_size;
    status.note = "Fresh Prefill (" +
                  std::to_string(prefix_tokens.size()) + " tokens) & Saved to Disk";
    if (status_out) *status_out = status;
    return true;
}

// =============================================================================
// SAVE TO DISK (atomic write dengan temp file)
// =============================================================================
bool PromptCacheManager::save_to_disk(const agent::runtime::ExecutionContext& ctx,
                                      const std::string& context_name,
                                      const std::string& file_path) {
    if (file_path.empty() || cached_state_.empty()) return false;

    std::error_code ec;
    std::filesystem::create_directories(
        std::filesystem::path(file_path).parent_path(), ec);

    std::string temp_path = file_path + ".tmp." +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    auto model = ctx.model();
    uint64_t model_size  = model->file_size();
    int64_t  model_mtime = model->mtime();
    uint64_t token_count = cached_tokens_.size();
    uint64_t state_size  = cached_state_.size();
    uint64_t state_hash  = fnv1a_64(cached_state_.data(), state_size);

    bool ok = write_binary(out, CACHE_MAGIC) &&
              write_binary(out, CACHE_VERSION) &&
              write_string(out, context_name) &&
              write_string(out, model->path()) &&
              write_binary(out, model_size) &&
              write_binary(out, model_mtime) &&
              write_binary(out, token_count);

    if (ok && token_count > 0) {
        out.write(reinterpret_cast<const char*>(cached_tokens_.data()),
                  token_count * sizeof(llama_token));
    }

    ok = ok && static_cast<bool>(out) &&
         write_binary(out, state_size) &&
         write_binary(out, state_hash);

    if (ok && state_size > 0) {
        out.write(reinterpret_cast<const char*>(cached_state_.data()), state_size);
    }

    out.flush();
    ok = ok && static_cast<bool>(out);
    out.close();

    if (!ok) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }

    std::filesystem::rename(temp_path, file_path, ec);
    return !ec;
}

// =============================================================================
// LOAD FROM DISK (dengan validasi ketat)
// =============================================================================
bool PromptCacheManager::load_from_disk(agent::runtime::ExecutionContext& ctx,
                                        const std::string& context_name,
                                        const std::string& file_path,
                                        const std::vector<llama_token>& expected_tokens) {
    std::ifstream in(file_path, std::ios::binary);
    if (!in) return false;

    uint32_t magic = 0, version = 0;
    uint64_t model_size = 0, token_count = 0, state_size = 0, state_hash = 0;
    int64_t  model_mtime = 0;
    std::string stored_context, stored_model_path;

    auto model = ctx.model();

    if (!read_binary(in, magic) || !read_binary(in, version) ||
        magic != CACHE_MAGIC || version != CACHE_VERSION ||
        !read_string(in, stored_context) ||
        !read_string(in, stored_model_path) ||
        !read_binary(in, model_size) ||
        !read_binary(in, model_mtime) ||
        !read_binary(in, token_count)) {
        return false;
    }

    // Validasi identitas
    if (stored_context != context_name ||
        stored_model_path != model->path() ||
        model_size != model->file_size() ||
        model_mtime != model->mtime() ||
        token_count != expected_tokens.size()) {
        return false;
    }

    // Baca tokens & validasi
    std::vector<llama_token> tokens(token_count);
    in.read(reinterpret_cast<char*>(tokens.data()), token_count * sizeof(llama_token));
    if (!in || tokens != expected_tokens) {
        return false;
    }

    // Baca state & validasi checksum
    if (!read_binary(in, state_size) || !read_binary(in, state_hash) ||
        state_size == 0 || state_size > (512ull * 1024ull * 1024ull)) {
        return false;
    }

    std::vector<uint8_t> state(state_size);
    in.read(reinterpret_cast<char*>(state.data()), state_size);
    if (!in || fnv1a_64(state.data(), state.size()) != state_hash) {
        return false;
    }

    // Restore ke context
    ctx.clear_kv();
    size_t loaded = ctx.restore_state(state.data(), state.size());
    if (loaded == 0) {
        ctx.clear_kv();
        return false;
    }

    ctx.append_past_tokens(tokens);
    cached_tokens_ = std::move(tokens);
    cached_state_  = std::move(state);
    return true;
}

// =============================================================================
// CLEAR MEMORY
// =============================================================================
void PromptCacheManager::clear_memory() {
    cached_state_.clear();
    cached_tokens_.clear();
    current_identity_.clear();
    current_file_path_.clear();
}

} // namespace agent::cache