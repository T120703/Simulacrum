#include "machina/machina.hpp"
#include "orchestra/machina_impl.hpp"

#include <future>
#include <utility>

namespace simulacrum::machina {
Machina::Machina() : impl_(std::make_unique<MachinaImpl>()) {}
Machina::~Machina() { if (impl_) impl_->shutdown(); }
void Machina::configure(const ConfigSource<MachinaConfig>& config) { if (impl_) impl_->configure(config); }
void Machina::preload(const std::vector<ConfigSource<ModelConfig>>& configs) { if (impl_) impl_->preload(configs); }
void Machina::preload(const ConfigSource<ModelConfig>& config) { if (impl_) impl_->preload(std::vector<ConfigSource<ModelConfig>>{config}); }
void Machina::unpin_model(const std::string& key) { if (impl_) impl_->unpin_model(key); }
void Machina::shutdown() { if (impl_) impl_->shutdown(); }
void Machina::reset_session(const std::string& id) { if (impl_) impl_->reset_session(id); }
void Machina::reset_session(const std::string& path, const std::string& id) { if (impl_) impl_->reset_session(path, id); }
void Machina::reset_all_sessions(const std::string& path) { if (impl_) impl_->reset_all_sessions(path); }
SubscriptionId Machina::subscribe(EventCallback listener) { return impl_ ? impl_->subscribe(std::move(listener)) : 0; }
void Machina::unsubscribe(SubscriptionId id) { if (impl_) impl_->unsubscribe(id); }
Result<GenerateResult> Machina::generate(const ConfigSource<ModelConfig>& config, const GenerateRequest& request) {
    return impl_ ? impl_->generate(config, request) : Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
}
GenerateHandle Machina::generate_async(const ConfigSource<ModelConfig>& config, GenerateRequest request) {
    if (impl_) return impl_->generate_async(config, std::move(request));
    std::promise<Result<GenerateResult>> promise;
    promise.set_value(Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown"));
    return GenerateHandle(promise.get_future(), nullptr);
}
Result<BatchGenerateResult> Machina::generate_batch(const BatchGenerateRequest& request) {
    return impl_ ? impl_->generate_batch(request) : Result<BatchGenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
}
BatchGenerateHandle Machina::generate_batch_async(BatchGenerateRequest request) {
    if (impl_) return impl_->generate_batch_async(std::move(request));
    std::promise<Result<BatchGenerateResult>> promise;
    promise.set_value(Result<BatchGenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown"));
    return BatchGenerateHandle(promise.get_future(), nullptr);
}
Result<BatchGenerateResult> Machina::generate_batch(const ConfigSource<ModelConfig>& config, const std::vector<GenerateRequest>& requests) {
    BatchGenerateRequest batch;
    batch.items.reserve(requests.size());
    for (const auto& request : requests) batch.items.push_back({config, request});
    return generate_batch(batch);
}
BatchGenerateHandle Machina::generate_batch_async(const ConfigSource<ModelConfig>& config, std::vector<GenerateRequest> requests) {
    BatchGenerateRequest batch;
    batch.items.reserve(requests.size());
    for (auto& request : requests) batch.items.push_back({config, std::move(request)});
    return generate_batch_async(std::move(batch));
}
} // namespace simulacrum::machina