#include "backend/backend_manager.hpp"

#include "llama.h"
#include "ggml-backend.h"

#include <mutex>
#include <cstdlib>
#include <algorithm>
#include <string>

namespace simulacrum::engine {

namespace {
std::recursive_mutex g_mutex;
bool g_initialized = false;
size_t g_clients = 0;
BackendConfig g_config{};
}

static void silent_llama_log(enum ggml_log_level level, const char* text, void* user_data) {
    (void)level;
    (void)text;
    (void)user_data;
}

void BackendManager::initialize(const BackendConfig& config) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    g_config = config;
    set_verbose(config.verbose_logging);

    if (g_initialized) {
        return; // idempotent
    }

    if (!config.backend_plugins_path.empty()) {
        setenv("GGML_BACKEND_PATH", config.backend_plugins_path.c_str(), 1);
    }

    llama_backend_init();
    ggml_backend_load_all();
    g_initialized = true;
}

void BackendManager::shutdown() {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    g_clients = 0;
    if (!g_initialized) {
        return; // idempotent
    }
    llama_backend_free();
    g_initialized = false;
}

void BackendManager::retain() {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    ++g_clients;
}

void BackendManager::release() {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    if (g_clients > 0) {
        --g_clients;
    }
    if (g_clients == 0 && g_initialized) {
        llama_backend_free();
        g_initialized = false;
    }
}

void BackendManager::set_verbose(bool enable) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    if (enable) {
        llama_log_set(nullptr, nullptr);
    } else {
        llama_log_set(silent_llama_log, nullptr);
    }
}

std::vector<std::string> BackendManager::get_available_devices() {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    if (!g_initialized) {
        initialize();
    }
    std::vector<std::string> devices;
    const size_t count = ggml_backend_dev_count();
    for (size_t i = 0; i < count; ++i) {
        const char* name = ggml_backend_dev_name(ggml_backend_dev_get(i));
        if (name && *name) {
            devices.emplace_back(name);
        }
    }
    return devices;
}

bool BackendManager::is_npu_available() {
    auto devices = get_available_devices();
    for (const auto& dev : devices) {
        std::string low = dev;
        std::transform(low.begin(), low.end(), low.begin(), ::tolower);
        if (low.find("rocket") != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool BackendManager::is_initialized() {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    return g_initialized;
}

} // namespace simulacrum::engine
