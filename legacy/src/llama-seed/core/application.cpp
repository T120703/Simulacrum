#include "llama-seed/core/application.hpp"
#include "llama-seed/core/application_config.hpp"
#include "llama-seed/core/log_capture.hpp"
#include <chrono>
#include <stdexcept>
#include <iostream>
#include <filesystem>

namespace llamaseed {

Application::Application(const std::string& model_path, int n_ctx, int n_threads)
    : system_prompt_(
        "Anda adalah asisten AI yang membantu dan patuh. "
        "Jika pengguna memberikan informasi spesifik seperti angka, kode, sandi, atau nama, "
        "Anda WAJIB mengingat dan mengulanginya secara persis seperti yang diberikan. "
        "Jangan memberikan jawaban generik atau menolak untuk mengulang informasi tersebut."
    ),
    current_n_threads_(n_threads),
    config_(ApplicationConfig::default_for_qwen3_0_6b(n_ctx, n_threads)),
    perf_controller_(cpu_topology_),
    cache_manager_(agent::cache::CacheConfig{
        .max_string_length = 8192,
        .max_state_bytes = config_.cache.max_state_bytes,
        .default_cache_dir = ".cache/prompt_cache"
    }) {
    config_.context.n_ctx = n_ctx;
    config_.context.n_threads = n_threads;
    if (!config_.system_prompt.empty()) system_prompt_ = config_.system_prompt;
    setup_intent_aware_injector();
    setup_instruction_injector();
    agent::runtime::ModelConfig mcfg;
    mcfg.model_path = model_path;
    mcfg.n_gpu_layers = 0;
    mcfg.load_mode = config_.llm_load_mode;
    mcfg.lazy_mode = config_.llm_lazy_mode;
    config_.context.type_k = config_.cache.type_k;
    config_.context.type_v = config_.cache.type_v;
    model_ = agent::runtime::LlamaModel::load_from_file(mcfg);
    context_ = std::make_unique<agent::runtime::ExecutionContext>(
        model_, config_.context, config_.sampler, config_.generation, config_.chat_tmpl);
    set_performance_mode(PerformanceMode::Hybrid);
}

Application::Application(const std::string& model_path, const ApplicationConfig& cfg)
    : system_prompt_("Kamu adalah J.O.S.I.E., asisten AI super-cerdas..."),
      current_n_threads_(cfg.context.n_threads),
      config_(cfg),
      perf_controller_(cpu_topology_),
      cache_manager_(agent::cache::CacheConfig{
          .max_string_length = 8192,
          .max_state_bytes = cfg.cache.max_state_bytes,
          .default_cache_dir = ".cache/prompt_cache"
      }),
      injector_(cfg.injection) {
    if (!config_.system_prompt.empty()) system_prompt_ = config_.system_prompt;
    setup_intent_aware_injector();
    setup_instruction_injector();
    agent::runtime::ModelConfig mcfg;
    mcfg.model_path = model_path;
    mcfg.n_gpu_layers = 0;
    mcfg.load_mode = config_.llm_load_mode;
    mcfg.lazy_mode = config_.llm_lazy_mode;
    config_.context.type_k = config_.cache.type_k;
    config_.context.type_v = config_.cache.type_v;
    model_ = agent::runtime::LlamaModel::load_from_file(mcfg);
    context_ = std::make_unique<agent::runtime::ExecutionContext>(
        model_, config_.context, config_.sampler, config_.generation, config_.chat_tmpl);
    set_performance_mode(PerformanceMode::Hybrid);
}

Application::~Application() {
    if (rag_manager_) rag_manager_->shutdown();
}

void Application::set_performance_mode(PerformanceMode mode) {
    perf_controller_.set_mode(mode, model_, context_, current_n_threads_);
}

void Application::set_cpu_affinity(const std::vector<int>& cores) {
    perf_controller_.set_manual_affinity(cores);
}

PerformanceMode Application::get_performance_mode() const {
    return perf_controller_.current_mode();
}

std::string Application::build_prompt() const {
    std::vector<common_chat_msg> msgs;
    msgs.push_back({"system", system_prompt_});
    auto recent = conversation_.recent_turns(6);
    for (const auto& msg : recent) {
        msgs.push_back({msg.role, msg.content});
    }
    auto params = model_->apply_template(msgs, {}, config_.chat_tmpl, true);
    return params.prompt.str();
}

Response Application::process_user_input(const std::string& user_input,
                                         const std::function<void(const std::string&)>& on_token,
                                         const std::function<void(size_t)>& on_prompt_ready,
                                         const std::function<void(const std::string&)>& on_log,
                                         bool strip_thinking) {
    auto t_total_start = std::chrono::steady_clock::now();
    Response resp;
    std::string processed_input = user_input;
    if (intent_aware_injector_) {
        InjectionState state;
        state.set("is_first_turn", conversation_.size() == 0);
        state.set("turn_count", static_cast<int>(conversation_.size()));
        state.set("context_usage_percent", 0.0f);
        auto result = intent_aware_injector_->process(user_input, state);
        processed_input = result.final_user_message;
        resp.applied_rules = result.applied_rules;
        const auto& matches = intent_aware_injector_->last_matches();
        if (!matches.empty()) {
            resp.intent_name = matches[0].key;
            resp.intent_confidence = matches[0].score;
        }
        if (on_log && !result.applied_rules.empty()) {
            std::string rules_str;
            for (const auto& r : result.applied_rules) {
                if (!rules_str.empty()) rules_str += ", ";
                rules_str += r;
            }
            on_log("[Intent] Applied rules: " + rules_str);
        }
        if (on_log && !resp.intent_name.empty()) {
            on_log("[Intent] Primary: " + resp.intent_name + " (confidence: " + std::to_string(resp.intent_confidence) + ")");
        }
    }
    conversation_.add_user(processed_input);
    std::string prompt = build_prompt();
    auto prompt_tokens = model_->tokenize(prompt, false, true);
    resp.stats.prompt_tokens = prompt_tokens.size();
    if (on_prompt_ready) on_prompt_ready(prompt_tokens.size());
    bool cache_used = false;
    if (system_cache_enabled_) {
        auto cache_result = cache_manager_.apply(*context_, system_prompt_, config_.chat_tmpl, "main_context");
        if (cache_result.success && cache_result.tokens > 0 && cache_result.tokens <= prompt_tokens.size()) {
            const size_t prefix_len = cache_result.tokens;
            if (on_log) on_log("[Cache " + cache_result.source + "] " + cache_result.message);
            if (prompt_tokens.size() > prefix_len) {
                std::vector<llama_token> new_tokens(prompt_tokens.begin() + static_cast<long>(prefix_len), prompt_tokens.end());
                if (!context_->decode_tokens(new_tokens, static_cast<int32_t>(prefix_len))) {
                    throw std::runtime_error("Gagal decode token baru setelah cache restore");
                }
            }
            resp.stats.cache_hit = true;
            resp.stats.reused_tokens = prefix_len;
            resp.stats.reuse_time_ms = cache_result.elapsed_ms;
            resp.stats.reuse_tps = (cache_result.elapsed_ms > 0.0) ? (prefix_len / (cache_result.elapsed_ms / 1000.0)) : 0.0;
            resp.stats.decode_time_ms = context_->get_last_decode_time_ms();
            resp.stats.prompt_tokens = context_->get_last_decode_tokens();
            resp.stats.decode_tps = (resp.stats.decode_time_ms > 0.0) ? (resp.stats.prompt_tokens / (resp.stats.decode_time_ms / 1000.0)) : 0.0;
            cache_used = true;
        } else if (on_log) {
            on_log("[Cache MISS/FALLBACK] " + cache_result.message);
        }
    }
    if (!cache_used) {
        context_->clear_kv();
        if (!context_->decode_tokens(prompt_tokens, 0)) {
            throw std::runtime_error("Gagal melakukan decode prompt");
        }
        resp.stats.decode_time_ms = context_->get_last_decode_time_ms();
        resp.stats.prompt_tokens = context_->get_last_decode_tokens();
        resp.stats.decode_tps = (resp.stats.decode_time_ms > 0.0) ? (resp.stats.prompt_tokens / (resp.stats.decode_time_ms / 1000.0)) : 0.0;
        resp.stats.cache_hit = false;
    }
    agent::runtime::ExecutionMetrics metrics{};
    {
        LogCapture capture;
        resp.content = context_->generate(256, {}, on_token, on_log, &metrics, strip_thinking);
        resp.system_logs = capture.get_lines();
    }
    resp.stats.gen_tokens = metrics.gen_tokens;
    resp.stats.gen_time_ms = metrics.gen_time_ms;
    resp.stats.gen_tps = metrics.generation_tps;
    const int CTX_SIZE = config_.context.n_ctx;
    resp.stats.context_size = CTX_SIZE;
    size_t total_used = resp.stats.prompt_tokens + resp.stats.gen_tokens;
    resp.stats.context_usage_percent = std::min(100.0, static_cast<double>(total_used) / CTX_SIZE * 100.0);
    conversation_.add_assistant(resp.content);
    auto t_total_end = std::chrono::steady_clock::now();
    resp.stats.total_time_ms = std::chrono::duration<double, std::milli>(t_total_end - t_total_start).count();
    return resp;
}

void Application::clear_conversation() {
    conversation_.clear();
    if (context_) context_->clear_kv();
}

std::string Application::get_model_info() const {
    std::filesystem::path p(model_->path());
    return p.filename().string() + " | Context: " + std::to_string(config_.context.n_ctx);
}

std::string Application::get_system_prompt() const {
    return system_prompt_;
}

void Application::setup_intent_aware_injector() {
    std::string emb_path = config_.embedding_model_path;
    if (emb_path.empty() || !std::filesystem::exists(emb_path)) {
        if (std::filesystem::exists("model")) {
            for (auto& e : std::filesystem::recursive_directory_iterator("model")) {
                if (e.is_regular_file() && e.path().extension() == ".gguf" && e.path().string().find("embed") != std::string::npos) {
                    emb_path = e.path().string();
                    break;
                }
            }
        }
        if (emb_path.empty() && std::filesystem::exists("/storage/emulated/0/Documents/LlamaSeed/model")) {
            for (auto& e : std::filesystem::recursive_directory_iterator("/storage/emulated/0/Documents/LlamaSeed/model")) {
                if (e.is_regular_file() && e.path().extension() == ".gguf" && e.path().string().find("embed") != std::string::npos) {
                    emb_path = e.path().string();
                    break;
                }
            }
        }
    }
    if (emb_path.empty()) {
        std::cerr << "[Intent] No embedding model found, intent-aware-injection disabled\n";
        return;
    }

    rag_manager_ = std::make_unique<llamaseed::rag::RagStoreManager>();
    llamaseed::rag::ManagerConfig mcfg;
    mcfg.max_total_ram_bytes = 40ull * 1024ull * 1024ull;
    mcfg.flush_on_evict = true;
    auto cfg_res = rag_manager_->configure(mcfg);
    if (!cfg_res) {
        std::cerr << "[Intent] RAG manager configure failed: " << cfg_res.error_message << "\n";
        rag_manager_.reset();
        return;
    }

    auto emb_provider = std::make_shared<LlamaEmbeddingProvider>();
    if (!emb_provider->initialize(emb_path)) {
        std::cerr << "[Intent] Failed to initialize embedding provider\n";
        return;
    }
    auto classifier = std::make_shared<IntentClassifier>(emb_provider);
    if (!classifier->load("data/intents.bin")) {
        classifier->register_intent("user_query", {"apa yang saya katakan","tampilkan pesan saya","ulang pertanyaan saya"});
        classifier->register_intent("assistant_response", {"apa jawaban kamu","tampilkan responsmu","apa yang kamu jawab"});
        classifier->register_intent("temporal", {"kemarin","tadi pagi","minggu lalu","bulan depan"});
        classifier->save("data/intents.bin");
    }
    auto injector = std::make_shared<InstructionInjector>(config_.injection);
    intent_aware_injector_ = std::make_unique<IntentAwareInjector>(classifier, injector);
    std::cout << "[Intent] Intent-aware-injection enabled with " << classifier->intent_count() << " intents\n";
}

void Application::setup_instruction_injector() {
    injector_.register_rule({
        .name = "first_turn_anchor",
        .condition = [](const InjectionState& s) { return s.get_bool("is_first_turn", true); },
        .instruction = [](const InjectionState&) { return "Ini awal percakapan. Perkenalkan dirimu secara singkat."; },
        .priority = 100,
        .group = "prefix"
    });
    injector_.register_rule({
        .name = "context_pressure",
        .condition = [](const InjectionState& s) { return s.get_float("context_usage_percent", 0.0f) > 80.0f; },
        .instruction = [](const InjectionState&) { return "Context hampir penuh. Jawab singkat."; },
        .priority = 95,
        .group = "prefix"
    });
    injector_.register_rule({
        .name = "multi_turn_context",
        .condition = [](const InjectionState& s) { return s.get_int("turn_count", 0) > 2; },
        .instruction = [](const InjectionState& s) { return "Percakapan sudah " + std::to_string(s.get_int("turn_count", 0)) + " turn. Pertahankan konteks."; },
        .priority = 85,
        .group = "prefix"
    });
}

} // namespace llamaseed
