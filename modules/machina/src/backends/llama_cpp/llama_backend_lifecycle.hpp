#pragma once

#include "machina/options.hpp"
#include "machina/status.hpp"

#include <string>
#include <vector>

namespace simulacrum::machina {

struct LlamaGlobalOptions {
    std::string plugins_path;
    std::string load_mode = "auto";
    std::string lazy_mode = "auto";
    bool enable_npu = true;
};

OperationStatus parse_llama_global_options(OptionView opts, LlamaGlobalOptions& out,
                                           std::string& error);

class LlamaBackendLifecycle {
public:
    static void retain(const LlamaGlobalOptions& opts, bool verbose);
    static void release();
    static void set_verbose(bool enable);
    static bool is_initialized();
    static std::vector<std::string> available_devices();
    static bool is_npu_available();

private:
    LlamaBackendLifecycle() = delete;
};

} // namespace simulacrum::machina
