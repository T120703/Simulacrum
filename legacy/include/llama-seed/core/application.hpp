#pragma once
#include "runtime.hpp"
#include "cache/cache_manager.hpp"
#include "llama-seed/core/conversation.hpp"
#include "rag-store/store_manager.hpp"
#include "llama-seed/core/llama_embedding_provider.hpp"
#include "llama-seed/platform/system_info.hpp"
#include "llama-seed/platform/performance_controller.hpp"
#include "llama-seed/platform/cpu_topology.hpp"
#include "llama-seed/core/intent_classifier.hpp"
#include "llama-seed/core/intent_aware_injector.hpp"
#include "llama-seed/core/instruction_injector.hpp"
#include "llama-seed/core/application_config.hpp"
#include "chat-interface/stats_formatter.hpp"
#include <string>
#include <memory>
#include <vector>
#include <functional>

namespace llamaseed {

using InferenceStats = ui::InferenceStats;

struct Response {
    std::string              content;
    InferenceStats           stats;
    std::vector<std::string> system_logs;
    std::string              rag_context;
    std::string              intent_name;
    float                    intent_confidence = 0.0f;
    std::vector<std::string> applied_rules;
};

class Application {
public:
    explicit Application(const std::string& model_path, int n_ctx = 2048, int n_threads = 4);
    explicit Application(const std::string& model_path, const ApplicationConfig& cfg);
    ~Application();
    Response process_user_input(const std::string& user_input,
                                const std::function<void(const std::string&)>& on_token = nullptr,
                                const std::function<void(size_t)>& on_prompt_ready = nullptr,
                                const std::function<void(const std::string&)>& on_log = nullptr,
                                bool strip_thinking = true);
    void clear_conversation();
    std::string get_model_info() const;
    std::string get_system_prompt() const;
    std::shared_ptr<agent::runtime::LlamaModel> model() const { return model_; }
    std::unique_ptr<agent::runtime::ExecutionContext>& context() { return context_; }
    ApplicationConfig& config() { return config_; }
    const ApplicationConfig& config() const { return config_; }
    void set_performance_mode(PerformanceMode mode);
    void set_cpu_affinity(const std::vector<int>& cores);
    PerformanceMode get_performance_mode() const;
    const CpuTopology& cpu_topology() const { return cpu_topology_; }
    void enable_system_cache(bool enable) { system_cache_enabled_ = enable; }
    void clear_system_cache() { cache_manager_.clear_memory(); }
    bool is_system_cache_enabled() const { return system_cache_enabled_; }
private:
    void _initialize_model(const std::string& model_path);
    std::string build_prompt() const;
    std::shared_ptr<agent::runtime::LlamaModel> model_;
    std::unique_ptr<agent::runtime::ExecutionContext> context_;
    Conversation conversation_;
    std::string system_prompt_;
    ApplicationConfig config_;
    int current_n_threads_ = 0;
    CpuTopology cpu_topology_;
    PerformanceController perf_controller_;
    agent::cache::PromptCacheManager cache_manager_;
    InstructionInjector injector_;
    std::unique_ptr<llamaseed::rag::RagStoreManager> rag_manager_;
    std::unique_ptr<IntentAwareInjector> intent_aware_injector_;
    void setup_intent_aware_injector();
    void setup_instruction_injector();
    bool system_cache_enabled_ = true;
};

} // namespace llamaseed
