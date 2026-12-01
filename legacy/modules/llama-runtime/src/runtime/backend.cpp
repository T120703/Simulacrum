#include "runtime/backend.hpp"
#include "llama.h"
#include "ggml-backend.h"
#include <mutex>
#include <cstdlib>
#include <algorithm>

namespace agent::runtime {

static std::once_flag g_backend_flag;

// Callback kosong: membuang semua pesan log bawaan llama.cpp
static void silent_llama_log(enum ggml_log_level level, const char* text, void* user_data) {
    (void)level;
    (void)text;
    (void)user_data;
}

void LlamaBackend::initialize(const BackendConfig& config) {
    std::call_once(g_backend_flag, [&config]() {
        static LlamaBackend instance(config);
    });
}

void LlamaBackend::set_verbose(bool enable) {
    if (enable) {
        // Pulihkan ke default (cetak log ke stderr)
        llama_log_set(nullptr, nullptr);
    } else {
        // Alihkan ke fungsi kosong (senyap)
        llama_log_set(silent_llama_log, nullptr);
    }
}

LlamaBackend::LlamaBackend(const BackendConfig& config) {
    // Matikan log sebelum inisialisasi apa pun jika verbose_logging = false
    set_verbose(config.verbose_logging);

    if (!config.backend_plugins_path.empty()) {
        setenv("GGML_BACKEND_PATH", config.backend_plugins_path.c_str(), 1);
    }

    llama_backend_init();
    ggml_backend_load_all();
}

LlamaBackend::~LlamaBackend() {
    llama_backend_free();
}

std::vector<std::string> LlamaBackend::get_available_devices() {
    initialize();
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

bool LlamaBackend::is_npu_available() {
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

} // namespace agent::runtime