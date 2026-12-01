#pragma once
#include "runtime/config.hpp"
#include <string>
#include <vector>

namespace agent::runtime {

class LlamaBackend {
public:
    static void initialize(const BackendConfig& config = {});
    
    // Matikan atau nyalakan log internal llama.cpp
    static void set_verbose(bool enable);

    static std::vector<std::string> get_available_devices();
    static bool is_npu_available();

private:
    explicit LlamaBackend(const BackendConfig& config);
    ~LlamaBackend();
    LlamaBackend(const LlamaBackend&) = delete;
    LlamaBackend& operator=(const LlamaBackend&) = delete;
};

} // namespace agent::runtime