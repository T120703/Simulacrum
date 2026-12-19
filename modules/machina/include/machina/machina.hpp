#pragma once

#include "machina/async_handle.hpp"
#include "machina/config.hpp"
#include "machina/event.hpp"
#include "machina/request.hpp"
#include "machina/status.hpp"
#include "machina/types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::machina {

class MachinaImpl;
class Machina {
public:
    Machina();
    ~Machina();
    Machina(const Machina&) = delete;
    Machina& operator=(const Machina&) = delete;
    void configure(const ConfigSource<MachinaConfig>& config);
    void preload(const std::vector<ConfigSource<ModelConfig>>& configs);
    void preload(const ConfigSource<ModelConfig>& config);
    void unpin_model(const std::string& model_path_or_key);
    void shutdown();
    void reset_session(const std::string& session_id);
    void reset_session(const std::string& config_or_model_path, const std::string& session_id);
    void reset_all_sessions(const std::string& config_or_model_path);
    SubscriptionId subscribe(EventCallback listener);
    void unsubscribe(SubscriptionId id);
    Result<GenerateResult> generate(const ConfigSource<ModelConfig>& config, const GenerateRequest& request);
    GenerateHandle generate_async(const ConfigSource<ModelConfig>& config, GenerateRequest request);
    Result<BatchGenerateResult> generate_batch(const BatchGenerateRequest& request);
    BatchGenerateHandle generate_batch_async(BatchGenerateRequest request);
    Result<BatchGenerateResult> generate_batch(const ConfigSource<ModelConfig>& config,
                                               const std::vector<GenerateRequest>& requests);
    BatchGenerateHandle generate_batch_async(const ConfigSource<ModelConfig>& config,
                                              std::vector<GenerateRequest> requests);
private:
    std::unique_ptr<MachinaImpl> impl_;
};

} // namespace simulacrum::machina
