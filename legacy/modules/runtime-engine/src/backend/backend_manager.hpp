#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::engine {

struct BackendConfig {
    std::string backend_plugins_path = "";
    bool        enable_npu           = true;
    bool        verbose_logging      = false;
};

class BackendManager {
public:
    static void initialize(const BackendConfig& config = {});
    static void shutdown();

    // Reference counting untuk mendukung multi-instance Runtime
    static void retain();
    static void release();

    static void set_verbose(bool enable);

    static std::vector<std::string> get_available_devices();
    static bool is_npu_available();

    static bool is_initialized();

private:
    BackendManager() = delete;
};

} // namespace simulacrum::engine
