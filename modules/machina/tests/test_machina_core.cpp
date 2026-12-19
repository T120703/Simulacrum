#include "machina/machina.hpp"
#include "orchestra/driver_registry.hpp"
#include "orchestra/execution_controller.hpp"
#include "orchestra/machina_impl.hpp"
#include "orchestra/model_residency_gate.hpp"
#include "primitive/model_pool.hpp"
#include "primitive/prompt_cache.hpp"
#include "primitive/stream_buffer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
using namespace simulacrum::machina;
namespace fs = std::filesystem;
fs::path test_root;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct ThreadJoiner {
    std::thread thread;
    explicit ThreadJoiner(std::thread value) : thread(std::move(value)) {}
    ~ThreadJoiner() { if (thread.joinable()) thread.join(); }
    ThreadJoiner(const ThreadJoiner&) = delete;
    ThreadJoiner& operator=(const ThreadJoiner&) = delete;
};
fs::path write_config(const std::string& name, const std::string& text) {
    const auto path = test_root / name;
    std::ofstream out(path); out << text; out.close();
    check(static_cast<bool>(out), "failed writing temporary config");
    return path;
}
void test_config_and_options() {
    TextInput text{"payload {text}", "{text}|{who}|{unknown}", {{"who", "{text}"}}};
    check(text.render() == "payload {text}|{text}|{unknown}", "TextInput substitution/anti-injection failed");
    BackendOptionMap options{{"flag", true}, {"signed", int64_t{7}}, {"count", int64_t{7}}, {"fraction", 2.5}, {"label", std::string("x")}};
    OptionView view(&options);
    check(view.get_bool("flag") && view.get_int("signed") == 7 && view.get_uint32("signed") == 7 &&
          view.get_uint64("signed") == 7 && view.get_double("fraction") == 2.5 && view.get_string("label") == "x", "OptionView typed access failed");
    check(view.get_bool("missing", true) && view.get_int("flag", 9) == 9 &&
          view.get_string("signed", "fallback") == "fallback" && view.get_string("count", "fallback") == "fallback", "OptionView fallback failed");
    auto root = load_machina_config(write_config("machina-root.json", R"({"load_strategy":"concurrent","execution_mode":"pooled","session":{"eviction":"fifo"},"backends":{"mock":{"flag":true,"signed":7,"fraction":2.5,"label":"x"}}})").string());
    auto nested = load_machina_config(write_config("machina-nested.json", R"({"machina":{"load_strategy":"sequential","execution_mode":"sequential","session":{"eviction":"none"}}})").string());
    check(root.load_strategy == LoadStrategy::Concurrent && load_strategy_name(root.load_strategy) == std::string("concurrent") && parse_load_strategy("parallel") == LoadStrategy::Concurrent && root.execution_mode == ExecutionMode::Pooled && root.session.eviction == SessionConfig::EvictionPolicy::FIFO, "root config enums or legacy load_strategy alias failed");
    check(nested.load_strategy == LoadStrategy::Sequential && nested.execution_mode == ExecutionMode::Sequential && nested.session.eviction == SessionConfig::EvictionPolicy::None, "nested config enums failed");
    const MachinaConfig& root_const = root;
    const auto root_options = root_const.backend_options("mock");
    check(root_options.get_bool("flag") && root_options.get_uint32("signed") == 7 && root_options.get_uint64("signed") == 7 && root_options.get_double("fraction") == 2.5 && root_options.get_string("label") == "x", "backend OptionView parse failed");
    for (const auto& item : std::vector<std::pair<std::string, std::string>>{{"bad-enum.json", R"({"execution_mode":"invalid"})"}, {"bad-type.json", R"({"verbose":"yes"})"}}) {
        bool rejected = false; try { (void)load_machina_config(write_config(item.first, item.second).string()); } catch (const std::runtime_error&) { rejected = true; }
        check(rejected, "invalid Machina config accepted");
    }
    const std::vector<std::pair<std::string, std::string>> models{{"llm", R"({"sampler":{"temperature":0.7}})"}, {"embedding", R"({"dimensions":4})"}, {"stt", R"({"language":"en"})"}, {"tts", R"({"default_speed":1.2})"}};
    for (const auto& item : models) {
        const std::string json = "{\"modality\":\"" + item.first + "\",\"path\":\"model.bin\",\"threads\":\"auto\",\"backends\":{\"mock\":{\"value\":1}},\"params\":" + item.second + "}";
        auto cfg = load_model_config(write_config("model-" + item.first + ".json", json).string());
        const ModelConfig& cfg_const = cfg;
        check(modality_name(cfg.modality) == item.first && cfg.threads == 0 && cfg_const.backend_options("mock").get_int("value") == 1, "model modality/auto/options parse failed");
    }
    bool bad_sampler = false; try { (void)load_model_config(write_config("bad-sampler.json", R"({"modality":"llm","path":"x","params":{"sampler":{"top_p":2}}})").string()); } catch (const std::runtime_error&) { bad_sampler = true; }
    check(bad_sampler, "invalid sampler accepted");
    bool bad_model = false; try { (void)load_model_config(write_config("bad-model.json", R"({"modality":"unknown","path":"x"})").string()); } catch (const std::runtime_error&) { bad_model = true; }
    check(bad_model, "invalid modality accepted");
}
void test_prompt_cache() {
    PersistentCacheMetadata meta; meta.session_id = "s"; meta.model_path = "m"; meta.type_k = 1; meta.anchor_turn = 2;
    PersistentCacheEntry entry{{1, 2, 3}, {4, 5, 6, 7}};
    const auto path = (test_root / "cache.llmcache").string(); PromptCache::save(path, meta, entry); PersistentCacheEntry loaded;
    check(PromptCache::load(path, meta, entry.tokens, loaded) && loaded.tokens == entry.tokens && loaded.state == entry.state, "prompt cache roundtrip failed");
    auto changed = meta; changed.type_k++;
    check(!PromptCache::load(path, changed, entry.tokens, loaded), "PromptCache accepted changed metadata");
    changed = meta; changed.anchor_turn++;
    check(!PromptCache::load(path, changed, entry.tokens, loaded), "PromptCache accepted changed anchor");
    { std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary); file.seekp(-1, std::ios::end); char byte = 0; file.write(&byte, 1); }
    check(!PromptCache::load(path, meta, entry.tokens, loaded), "PromptCache accepted corrupted payload");
}
void test_stream_buffer() {
    { std::string streamed, full, stop; StreamBuffer buffer({"END"}, [&](std::string_view value) { streamed.append(value); });
      check(buffer.process_piece("abcENDtail", full, stop) && full == "abc" && streamed == "abc" && stop == "END", "stop sequence output wrong"); }
    { std::string streamed, full, stop; StreamBuffer buffer({"AAA", "BBB"}, [&](std::string_view value) { streamed.append(value); });
      check(!buffer.process_piece("hi ", full, stop) && !buffer.process_piece("BB", full, stop), "partial stop matched early");
      check(streamed == "hi " && buffer.process_piece("BxxAAA", full, stop) && full == "hi " && stop == "BBB", "earliest stop tie-breaking failed"); }
    { std::string streamed, full, stop; std::vector<std::string> chunks; StreamBuffer buffer({"STOP"}, [&](std::string_view value) { chunks.emplace_back(value); streamed.append(value); });
      const std::string input = "a\xE2\x82\xAC\xF0\x9F\x98\x80z";
      for (char byte : input) check(!buffer.process_piece(std::string_view(&byte, 1), full, stop), "unexpected UTF-8 stop");
      buffer.flush_remaining(); check(full == input && streamed == input, "split UTF-8 corrupted");
      for (const auto& chunk : chunks) check(chunk != "\xE2" && chunk != "\xE2\x82" && chunk != "\xF0" && chunk != "\xF0\x9F" && chunk != "\xF0\x9F\x98", "incomplete UTF-8 sequence emitted"); }
    { std::string streamed, full, stop; StreamBuffer buffer({"END"}, [&](std::string_view value) { streamed.append(value); });
      check(!buffer.process_piece("hello EN", full, stop) && streamed == "hello ", "partial suffix leaked");
      buffer.flush_remaining(); check(full == "hello EN" && streamed == "hello EN", "flush lost suffix"); }
}
struct MockState {
    std::atomic<unsigned> initializes{0}, shutdowns{0}, loads{0}, singles{0}, batches{0};
    std::mutex mutex; std::vector<size_t> batch_sizes;
};
class MockInstance final : public IModelInstance {
public:
    MockInstance(MockState& state, Modality modality, bool native, bool fallback, int delay_ms = 0, ModelCapabilities caps = {})
        : state_(state), modality_(modality), native_(native), fallback_(fallback), delay_ms_(delay_ms), caps_(std::move(caps)) { caps_.native_batch = native_; caps_.multi_sequence = native_; }
    Modality modality() const override { return modality_; }
    std::string backend_name() const override { return "mock"; }
    ModelCapabilities capabilities() const override { return caps_; }
    std::string model_id() const override { return "mock-model"; }
    std::string model_version() const override { return "v1"; }
    int32_t embedding_dimension() const override { return 4; }
    EmbeddingPooling embedding_pooling() const override { return EmbeddingPooling::Mean; }
    uint32_t context_size() const override { return 2048; }
    OperationStatus execute(const PreparedRequest& req, IEventSink& sink, std::string& error) override {
        ++state_.singles;
        if (modality_ == Modality::Embedding) { const float values[]{3, 4, 0, 0}; GenerateEvent event; event.kind = EventKind::EmbeddingReady; event.modality = modality_; event.batch_index = req.batch_index; event.payload = EmbeddingData{values, 4, nullptr}; sink.emit(event); return OperationStatus::Success; }
        if (modality_ == Modality::Stt) {
            for (const auto& pair : std::vector<std::pair<double, const char*>>{{0.0, "halo"}, {1.5, "dunia"}}) { GenerateEvent segment; segment.kind = EventKind::Segment; segment.modality = modality_; segment.payload = SegmentData{pair.first, pair.first + 1.5, pair.second}; sink.emit(segment); GenerateEvent delta; delta.kind = EventKind::TextDelta; delta.modality = modality_; delta.payload = TextDeltaData{pair.second, -1}; sink.emit(delta); } return OperationStatus::Success;
        }
        if (modality_ == Modality::Tts) { const float samples[]{0.1f, 0.2f, 0.3f, 0.4f}; for (int i = 0; i < 6; ++i) { if (delay_ms_) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms_)); GenerateEvent chunk; chunk.kind = EventKind::AudioChunk; chunk.modality = modality_; chunk.payload = AudioChunkData{samples, 4, 16000}; if (!sink.emit(chunk)) break; } return OperationStatus::Success; }
        std::string text;
        if (const auto* input = std::get_if<TextInput>(&req.input)) text = input->render();
        else if (const auto* chat = std::get_if<ChatInput>(&req.input)) for (const auto& message : chat->messages) { if (!text.empty()) text += "|"; text += message.role + ":" + message.content; }
        if (text == "FAIL_EXEC") { error = "forced execute error"; return OperationStatus::ErrorInternal; }
        if (text == "SLOW_STREAM") { for (int i = 0; i < 40; ++i) { if (sink.is_aborted()) break; std::this_thread::sleep_for(std::chrono::milliseconds(10)); GenerateEvent event; event.kind = EventKind::TextDelta; event.modality = modality_; event.batch_index = req.batch_index; event.payload = TextDeltaData{"tok", i}; if (!sink.emit(event)) break; } return OperationStatus::Success; }
        if (text == "THINK_CHUNKS") { GenerateEvent ready; ready.kind = EventKind::PromptReady; ready.modality = modality_; ready.payload = PromptReadyData{12, 4}; sink.emit(ready); int32_t token = 1; for (const auto& piece : std::vector<std::string>{"<th", "ink>step ", "1</th", "ink>final"}) { GenerateEvent event; event.kind = EventKind::TextDelta; event.modality = modality_; event.payload = TextDeltaData{piece, token++}; if (!sink.emit(event)) break; } return OperationStatus::Success; }
        if (text == "DIRECT_REASONING") { GenerateEvent reasoning; reasoning.kind = EventKind::ReasoningDelta; reasoning.modality = modality_; reasoning.payload = ReasoningDeltaData{"plan"}; if (!sink.emit(reasoning)) return OperationStatus::Success; GenerateEvent event; event.kind = EventKind::TextDelta; event.modality = modality_; event.payload = TextDeltaData{"answer", 10}; sink.emit(event); return OperationStatus::Success; }
        if (text == "REPEAT_TOKENS") { for (int i = 0; i < 10; ++i) { GenerateEvent event; event.kind = EventKind::TextDelta; event.modality = modality_; event.payload = TextDeltaData{"x", 77}; if (!sink.emit(event)) break; } return OperationStatus::Success; }
        if (delay_ms_) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms_));
        GenerateEvent delta; delta.kind = EventKind::TextDelta; delta.modality = modality_; delta.batch_index = req.batch_index; delta.payload = TextDeltaData{text, -1}; sink.emit(delta);
        GenerateEvent end; end.kind = EventKind::Completed; end.modality = modality_; end.batch_index = req.batch_index; end.payload = CompletedData{FinishReason::EOG, {}}; sink.emit(end); return OperationStatus::Success;
    }
    OperationStatus execute_batch(const std::vector<PreparedSlot>& slots, bool, std::vector<OperationStatus>& statuses, std::vector<std::string>& errors) override {
        ++state_.batches; { std::lock_guard<std::mutex> lock(state_.mutex); state_.batch_sizes.push_back(slots.size()); }
        if (fallback_) return OperationStatus::ErrorUnsupportedFeature;
        statuses.assign(slots.size(), OperationStatus::Success); errors.assign(slots.size(), {}); if (delay_ms_) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms_));
        for (const auto& slot : slots) { if (slot.request.is_aborted()) continue; if (modality_ == Modality::Embedding) { const float values[]{3, 4, 0, 0}; GenerateEvent ready; ready.kind = EventKind::EmbeddingReady; ready.modality = modality_; ready.batch_index = slot.request.batch_index; ready.payload = EmbeddingData{values, 4, nullptr}; slot.sink->emit(ready); continue; } const auto* input = std::get_if<TextInput>(&slot.request.input); const std::string text = input ? input->render() : std::string{}; GenerateEvent delta; delta.kind = EventKind::TextDelta; delta.modality = modality_; delta.batch_index = slot.request.batch_index; delta.payload = TextDeltaData{text, -1}; slot.sink->emit(delta); GenerateEvent end; end.kind = EventKind::Completed; end.modality = modality_; end.batch_index = slot.request.batch_index; end.payload = CompletedData{FinishReason::EOG, {}}; slot.sink->emit(end); }
        return OperationStatus::Success;
    }
private: MockState& state_; Modality modality_; bool native_; bool fallback_; int delay_ms_; ModelCapabilities caps_;
};
class MockDriver final : public IBackendDriver {
public:
    explicit MockDriver(bool native = false, bool fallback = false, int delay_ms = 0, bool all_modalities = false) : native_(native), fallback_(fallback), delay_ms_(delay_ms), all_modalities_(all_modalities) {}
    std::string name() const override { return "mock"; }
    bool supports(Modality modality) const override { return all_modalities_ ? modality != Modality::Auto : modality == Modality::Llm || modality == Modality::Embedding; }
    OperationStatus initialize(OptionView, bool, std::string&) override { ++state.initializes; return OperationStatus::Success; }
    void update_options(OptionView, bool) override {}
    void shutdown() override { ++state.shutdowns; }
    Result<std::unique_ptr<IModelInstance>> load_model(const ModelConfig& config, OptionView, const MachinaConfig&) override { ++state.loads; return Result<std::unique_ptr<IModelInstance>>::success(std::make_unique<MockInstance>(state, config.modality, native_, fallback_, delay_ms_)); }
    MockState state;
private: bool native_; bool fallback_; int delay_ms_; bool all_modalities_;
};
ModelConfig make_config(const char* path, Modality modality = Modality::Llm) { ModelConfig config; config.modality = modality; config.backend = "mock"; config.path = path; return config; }
GenerateRequest make_request(std::string text) { GenerateRequest request; request.input = TextInput{std::move(text), {}, {}}; return request; }
struct PoolCounters { std::atomic<unsigned> loads{0}, live{0}; unsigned reset_session = 0, reset_all = 0; };
class PoolInstance final : public IModelInstance {
public: explicit PoolInstance(PoolCounters& counters) : counters_(counters) { ++counters_.live; } ~PoolInstance() override { --counters_.live; } Modality modality() const override { return Modality::Llm; } std::string backend_name() const override { return "pool"; } ModelCapabilities capabilities() const override { return {}; } OperationStatus execute(const PreparedRequest&, IEventSink&, std::string&) override { return OperationStatus::Success; } void reset_session(const std::string&) override { ++counters_.reset_session; } void reset_all_sessions() override { ++counters_.reset_all; }
private: PoolCounters& counters_;
};
class PoolDriver final : public IBackendDriver {
public: std::string name() const override { return "pool"; } bool supports(Modality modality) const override { return modality == Modality::Llm; } OperationStatus initialize(OptionView, bool, std::string&) override { return OperationStatus::Success; } void update_options(OptionView, bool) override {} void shutdown() override {} OperationStatus validate_model_options(Modality, OptionView options, std::string& error) const override { if (options.get_bool("invalid", false)) { error = "invalid option"; return OperationStatus::ErrorInvalidConfig; } return OperationStatus::Success; } Result<std::unique_ptr<IModelInstance>> load_model(const ModelConfig&, OptionView options, const MachinaConfig&) override { ++counters.loads; if (options.get_bool("load_fail", false)) return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelLoadFailed, "forced load failure"); return Result<std::unique_ptr<IModelInstance>>::success(std::make_unique<PoolInstance>(counters)); } PoolCounters counters;
};
void test_model_pool() {
    PoolDriver driver; ModelPool pool; MachinaConfig env;
    auto a = make_config("/pool-a"), b = make_config("/pool-b"), c = make_config("/pool-c"); a.backend_options("pool")["threads"] = int64_t{1}; b.backend_options("pool")["threads"] = int64_t{2};
    check(ModelPool::make_instance_key("pool", a) != ModelPool::make_instance_key("pool", b), "backend option hash omitted from instance key");
    auto stt1 = make_config("/stt-vad", Modality::Stt), stt2 = stt1; SttParams p1, p2; p2.enable_vad = true; p2.vad_threshold = 0.7f; stt1.stt = p1; stt2.stt = p2;
    check(ModelPool::make_instance_key("pool", stt1) != ModelPool::make_instance_key("pool", stt2), "STT key omitted VAD config");
    auto invalid = make_config("/pool-invalid"); invalid.backend_options("pool")["invalid"] = true; auto failed = pool.acquire(driver, invalid, env);
    check(!failed && failed.status == OperationStatus::ErrorInvalidConfig && pool.resident_models().empty(), "invalid options leaked pool entry");
    auto load_fail = make_config("/pool-load-fail"); load_fail.backend_options("pool")["load_fail"] = true; failed = pool.acquire(driver, load_fail, env);
    check(!failed && failed.status == OperationStatus::ErrorModelLoadFailed && pool.resident_models().empty(), "failed load was not pruned");
    auto la = pool.acquire(driver, a, env); check(static_cast<bool>(la), "acquire A failed"); la.value.release(); std::this_thread::sleep_for(std::chrono::milliseconds(3));
    auto lb = pool.acquire(driver, b, env); check(static_cast<bool>(lb), "acquire B failed"); lb.value.release(); std::this_thread::sleep_for(std::chrono::milliseconds(3));
    auto lc = pool.acquire(driver, c, env); check(static_cast<bool>(lc), "acquire C failed");
    const auto ka = utils::canonical_model_key(a.path), kb = utils::canonical_model_key(b.path), kc = utils::canonical_model_key(c.path);
    pool.enforce_quota({}, 2); auto resident = pool.resident_models();
    check(resident.size() == 2 && std::none_of(resident.begin(), resident.end(), [&](const auto& e) { return e.canonical_model_key == ka; }) && std::any_of(resident.begin(), resident.end(), [&](const auto& e) { return e.canonical_model_key == kb; }) && std::any_of(resident.begin(), resident.end(), [&](const auto& e) { return e.canonical_model_key == kc; }), "quota 2 did not evict LRU A while retaining B and leased C");
    ModelPool admission_pool; auto admission_a = admission_pool.acquire(driver, a, env); check(static_cast<bool>(admission_a), "admission A failed"); admission_a.value.release(); auto admission_b = admission_pool.acquire(driver, b, env); check(static_cast<bool>(admission_b), "admission B failed"); admission_b.value.release(); admission_pool.enforce_quota({kc}, 2); auto admission_resident = admission_pool.resident_models(); check(admission_resident.size() == 1 && admission_resident.front().canonical_model_key == kb, "quota did not reserve a slot for the pending model admission"); auto admission_c = admission_pool.acquire(driver, c, env); check(static_cast<bool>(admission_c) && admission_pool.resident_models().size() == 2, "pending model admission exceeded quota"); admission_c.value.release();
    pool.enforce_quota({}, 1); resident = pool.resident_models(); check(resident.size() == 1 && resident.front().canonical_model_key == kc, "quota 1 did not account for leased non-protected C");
    pool.reset_session(c.path, "session"); pool.reset_all_sessions(c.path); check(driver.counters.reset_session == 1 && driver.counters.reset_all == 1, "reset calls not forwarded"); lc.value.release();
    lb = pool.acquire(driver, b, env); check(static_cast<bool>(lb), "re-acquire B failed"); lb.value.release(); pool.enforce_quota({kb}, 1); resident = pool.resident_models(); check(resident.size() == 1 && resident.front().canonical_model_key == kb, "protected B evicted");
}
void test_event_pipeline_modalities() {
    MachinaImpl impl; auto driver = std::make_shared<MockDriver>(false, false, 0, true); impl.register_driver(driver); MachinaConfig env;
    env.default_backends.llm = "mock"; env.default_backends.embedding = "mock"; env.default_backends.stt = "mock"; env.default_backends.tts = "mock"; env.batch_pool.enabled = true; env.batch_pool.embedding_batch_size = 1; env.batch_pool.embedding_cache_size = 16; impl.configure(ConfigSource<MachinaConfig>(env));
    std::vector<EventKind> events; auto subscription = impl.subscribe([&](const GenerateEvent& event) { events.push_back(event.kind); }); check(subscription != 0, "subscribe failed"); auto llm = make_config("/llm-events");
    auto result = impl.generate(ConfigSource<ModelConfig>(llm), make_request("hello")); check(result && result.value.as_text()->text == "hello", "basic generation failed"); check(std::find(events.begin(), events.end(), EventKind::Started) != events.end() && std::find(events.begin(), events.end(), EventKind::TextDelta) != events.end() && std::find(events.begin(), events.end(), EventKind::Completed) != events.end(), "subscriber lifecycle events missing");
    const auto count = events.size(); impl.unsubscribe(subscription); result = impl.generate(ConfigSource<ModelConfig>(llm), make_request("after-unsubscribe")); check(result && events.size() == count, "unsubscribed callback still ran");
    { std::string reasoning; bool metrics = false; auto request = make_request("THINK_CHUNKS"); request.options.strip_thinking = true; request.options.collect_metrics = true; request.on_event = [&](const GenerateEvent& event) { if (event.kind == EventKind::ReasoningDelta) reasoning.append(std::get<ReasoningDeltaData>(event.payload).text); if (event.kind == EventKind::Metrics) metrics = true; }; auto value = impl.generate(ConfigSource<ModelConfig>(llm), request); check(value && value.value.as_text()->text == "final" && value.value.as_text()->reasoning == "step 1" && reasoning == "step 1" && metrics && value.value.metrics.prompt_tokens == 12 && value.value.metrics.reused_tokens == 4 && value.value.metrics.gen_tokens == 4, "think stripping/metrics failed"); }
    { auto request = make_request("THINK_CHUNKS"); request.options.strip_thinking = false; auto value = impl.generate(ConfigSource<ModelConfig>(llm), request); check(value && value.value.as_text()->text == "<think>step 1</think>final" && value.value.as_text()->reasoning == "step 1", "think passthrough failed"); }
    { auto request = make_request("DIRECT_REASONING"); request.options.strip_thinking = true; auto value = impl.generate(ConfigSource<ModelConfig>(llm), request); check(value && value.value.as_text()->reasoning == "plan" && value.value.as_text()->text == "answer", "direct reasoning stripped incorrectly"); }
    { auto request = make_request("DIRECT_REASONING"); request.options.strip_thinking = false; auto value = impl.generate(ConfigSource<ModelConfig>(llm), request); check(value && value.value.as_text()->reasoning == "plan" && value.value.as_text()->text == "plananswer", "direct reasoning passthrough failed"); }
    { auto cfg = make_config("/llm-system"); LlmParams params; params.system_prompt = "SYS"; cfg.llm = params; auto text = impl.generate(ConfigSource<ModelConfig>(cfg), make_request("hi")); check(text && text.value.as_text()->text == "SYS\n\nhi", "system prompt TextInput failed"); GenerateRequest request; ChatInput chat; ChatMessage user; user.role = "user"; user.content = "hello"; chat.messages.push_back(std::move(user)); request.input = std::move(chat); auto response = impl.generate(ConfigSource<ModelConfig>(cfg), request); check(response && response.value.as_text()->text == "system:SYS|user:hello", "system prompt ChatInput failed"); }
    { auto cfg = make_config("/llm-repeat"); LlmParams params; params.max_token_repeat_streak = 3; cfg.llm = params; auto repeated = impl.generate(ConfigSource<ModelConfig>(cfg), make_request("REPEAT_TOKENS")); check(repeated && repeated.value.finish_reason == FinishReason::EOG && repeated.value.as_text()->generated_tokens.size() == 2, "repeat streak failed"); auto zero = make_request("hello"); zero.options.max_tokens = 0; auto limited = impl.generate(ConfigSource<ModelConfig>(llm), zero); check(limited && limited.value.finish_reason == FinishReason::Length && limited.value.as_text()->text.empty(), "max_tokens 0 leaked tokens"); auto grammar = make_request("hello"); grammar.options.grammar_gbnf = "root ::= \"a\""; auto unsupported = impl.generate(ConfigSource<ModelConfig>(llm), grammar); check(!unsupported && unsupported.status == OperationStatus::ErrorUnsupportedFeature, "unsupported grammar accepted"); }
    { auto cfg = make_config("/embedding-cache", Modality::Embedding); EmbeddingParams params; params.normalize = true; params.dimensions = 4; cfg.embedding = params; auto before = driver->state.singles.load(); auto first = impl.generate(ConfigSource<ModelConfig>(cfg), make_request("embed me")); check(first && !first.value.metrics.cache_hit && std::fabs(first.value.as_embedding()->values[0] - 0.6f) < 1e-4f && std::fabs(first.value.as_embedding()->values[1] - 0.8f) < 1e-4f && driver->state.singles.load() == before + 1, "embedding normalization failed"); auto second = impl.generate(ConfigSource<ModelConfig>(cfg), make_request("embed me")); check(second && second.value.metrics.cache_hit && driver->state.singles.load() == before + 1 && std::fabs(second.value.as_embedding()->values[0] - 0.6f) < 1e-4f, "embedding cache hit failed"); auto mismatch = cfg; mismatch.embedding->dimensions = 8; auto bad = impl.generate(ConfigSource<ModelConfig>(mismatch), make_request("embed me")); check(!bad && bad.status == OperationStatus::ErrorInvalidConfig, "embedding mismatch accepted"); }
    { auto cfg = make_config("/stt", Modality::Stt); GenerateRequest request; AudioInput audio; audio.audio.samples = {0.0f, 0.1f}; audio.audio.sample_rate = 16000; request.input = std::move(audio); auto transcript = impl.generate(ConfigSource<ModelConfig>(cfg), request); check(transcript && transcript.value.as_transcript()->text == "halo dunia" && transcript.value.as_transcript()->segments.size() == 2 && transcript.value.as_transcript()->audio_duration_sec == 3.0, "STT duplicate transcript"); }
    { auto cfg = make_config("/tts", Modality::Tts); auto output = impl.generate(ConfigSource<ModelConfig>(cfg), make_request("speak")); check(output && output.value.as_audio()->audio.samples.size() == 24 && output.value.as_audio()->audio.sample_rate == 16000, "TTS accumulation failed"); auto abort = std::make_shared<std::atomic<bool>>(false); auto request = make_request("speak"); request.abort_signal = abort; size_t chunks = 0; request.on_event = [&](const GenerateEvent& event) { if (event.kind == EventKind::AudioChunk && ++chunks == 2) abort->store(true); }; auto cancelled = impl.generate(ConfigSource<ModelConfig>(cfg), request); check(cancelled && cancelled.value.finish_reason == FinishReason::Cancelled && chunks == 2, "TTS early cancellation failed"); }
    impl.shutdown();
}
void test_orchestra_components() {
    MachinaConfig config; config.max_loaded_models = 1; config.max_queue_size = 4; ModelResidencyGate gate; gate.update_config(config); gate.pin("one"); std::promise<OperationStatus> gate_promise; auto gate_future = gate_promise.get_future();
    { ThreadJoiner waiter(std::thread([&] { std::unique_ptr<ModelResidencyGate::Guard> guard; gate_promise.set_value(gate.acquire("two", false, guard)); })); std::this_thread::sleep_for(std::chrono::milliseconds(20)); gate.unpin("one"); check(gate_future.wait_for(std::chrono::seconds(3)) == std::future_status::ready && gate_future.get() == OperationStatus::Success, "unpin failed to wake residency waiter"); }
    { MachinaConfig bounded; bounded.max_loaded_models = 1; bounded.queue_timeout_ms = 25; ModelResidencyGate timeout_gate; timeout_gate.update_config(bounded); timeout_gate.pin("held"); std::unique_ptr<ModelResidencyGate::Guard> guard; check(timeout_gate.acquire("waiting", false, guard) == OperationStatus::ErrorTimeout && !guard, "model residency queue timeout status wrong"); }
    { MachinaConfig bounded; bounded.max_loaded_models = 1; bounded.max_queue_size = 1; bounded.queue_timeout_ms = 2000; ModelResidencyGate queue_gate; queue_gate.update_config(bounded); queue_gate.pin("held"); std::promise<OperationStatus> queued_promise; auto queued_future = queued_promise.get_future(); ThreadJoiner waiter(std::thread([&] { std::unique_ptr<ModelResidencyGate::Guard> guard; queued_promise.set_value(queue_gate.acquire("queued", false, guard)); })); std::this_thread::sleep_for(std::chrono::milliseconds(30)); std::unique_ptr<ModelResidencyGate::Guard> rejected_guard; check(queue_gate.acquire("rejected", false, rejected_guard) == OperationStatus::ErrorBusy, "model residency queue limit did not reject excess waiter"); queue_gate.unpin("held"); check(queued_future.wait_for(std::chrono::seconds(3)) == std::future_status::ready && queued_future.get() == OperationStatus::Success, "queued model did not enter after unpin"); }
    { MachinaConfig bounded; bounded.max_loaded_models = 2; ModelResidencyGate concurrent; concurrent.update_config(bounded); std::unique_ptr<ModelResidencyGate::Guard> a1, a2, b1; check(concurrent.acquire("A", false, a1) == OperationStatus::Success && concurrent.acquire("A", false, a2) == OperationStatus::Success && concurrent.acquire("B", false, b1) == OperationStatus::Success && concurrent.active_model_count() == 2 && concurrent.occupied_slot_count() == 2, "same-model leases consumed multiple residency slots"); std::promise<OperationStatus> c_promise; auto c_future = c_promise.get_future(); ThreadJoiner waiter(std::thread([&] { std::unique_ptr<ModelResidencyGate::Guard> c; c_promise.set_value(concurrent.acquire("C", false, c)); })); std::this_thread::sleep_for(std::chrono::milliseconds(20)); a1.reset(); check(c_future.wait_for(std::chrono::milliseconds(10)) == std::future_status::timeout, "residency slot released while another lease still used model A"); a2.reset(); check(c_future.wait_for(std::chrono::seconds(3)) == std::future_status::ready && c_future.get() == OperationStatus::Success, "waiting model did not enter after final A lease released"); }
    std::unique_ptr<ModelResidencyGate::Guard> first, second; check(gate.acquire("two", false, first) == OperationStatus::Success && gate.acquire("two", false, second) == OperationStatus::Success, "same-model residency reuse failed"); second.reset(); first.reset();
    ModelResidencyGate shutting; shutting.update_config(config); shutting.pin("held"); std::promise<OperationStatus> shutdown_promise; auto shutdown_future = shutdown_promise.get_future();
    { ThreadJoiner waiter(std::thread([&] { std::unique_ptr<ModelResidencyGate::Guard> guard; shutdown_promise.set_value(shutting.acquire("blocked", false, guard)); })); std::this_thread::sleep_for(std::chrono::milliseconds(20)); shutting.shutdown(); check(shutdown_future.wait_for(std::chrono::seconds(3)) == std::future_status::ready && shutdown_future.get() == OperationStatus::ErrorShutdown, "gate shutdown failed to wake waiter"); }
    config.execution_mode = ExecutionMode::Pooled; config.max_concurrency = 2; ExecutionController controller; controller.update_config(config); std::unique_ptr<ExecutionController::Guard> slots[2]; check(controller.acquire_slot(slots[0]) == OperationStatus::Success && controller.acquire_slot(slots[1]) == OperationStatus::Success, "execution slots unavailable"); std::promise<OperationStatus> slot_promise; auto slot_future = slot_promise.get_future();
    { ThreadJoiner waiter(std::thread([&] { std::unique_ptr<ExecutionController::Guard> guard; slot_promise.set_value(controller.acquire_slot(guard)); })); std::this_thread::sleep_for(std::chrono::milliseconds(20)); slots[0].reset(); check(slot_future.wait_for(std::chrono::seconds(3)) == std::future_status::ready && slot_future.get() == OperationStatus::Success, "execution slot not reused"); }
    ExecutionController stopped; stopped.update_config(config); std::unique_ptr<ExecutionController::Guard> held[2]; check(stopped.acquire_slot(held[0]) == OperationStatus::Success && stopped.acquire_slot(held[1]) == OperationStatus::Success, "shutdown slot setup failed"); std::promise<OperationStatus> stopped_promise; auto stopped_future = stopped_promise.get_future();
    { ThreadJoiner waiter(std::thread([&] { std::unique_ptr<ExecutionController::Guard> guard; stopped_promise.set_value(stopped.acquire_slot(guard)); })); std::this_thread::sleep_for(std::chrono::milliseconds(20)); stopped.shutdown(); check(stopped_future.wait_for(std::chrono::seconds(3)) == std::future_status::ready && stopped_future.get() == OperationStatus::ErrorShutdown, "execution shutdown did not wake waiter"); }
    held[0].reset(); held[1].reset(); DriverRegistry registry; auto driver = std::make_shared<MockDriver>(); registry.register_driver(driver); MachinaConfig drivers; drivers.default_backends.llm = "mock"; auto resolved = registry.resolve(Modality::Llm, "mock", drivers); check(resolved && driver->state.initializes == 1, "registry initialization failed"); resolved = registry.resolve(Modality::Llm, "mock", drivers); check(resolved && driver->state.initializes == 1, "registry initialized twice"); auto missing = registry.resolve(Modality::Llm, "absent", drivers); check(!missing && missing.status == OperationStatus::ErrorBackendNotAvailable, "missing backend status wrong"); auto unsupported = registry.resolve(Modality::Stt, "mock", drivers); check(!unsupported && unsupported.status == OperationStatus::ErrorUnsupportedModality, "unsupported modality status wrong"); registry.update_config(drivers); registry.shutdown_all(); check(driver->state.shutdowns == 1, "registry shutdown failed");
}
void test_async_cancel_and_residency_e2e() {
    MachinaImpl impl; auto driver = std::make_shared<MockDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; env.max_loaded_models = 1; env.load_strategy = LoadStrategy::Concurrent; impl.configure(ConfigSource<MachinaConfig>(env)); auto a = make_config("/async-a");
    auto handle = impl.generate_async(ConfigSource<ModelConfig>(a), make_request("SLOW_STREAM")); std::this_thread::sleep_for(std::chrono::milliseconds(30)); handle.cancel(); check(handle.is_cancelled() && handle.wait_for(std::chrono::seconds(3)), "async cancel/wait failed"); auto cancelled = handle.get(); check(cancelled && cancelled.value.finish_reason == FinishReason::Cancelled, "async cancel result wrong");
    a.pin_in_memory = true; auto pinned = impl.generate(ConfigSource<ModelConfig>(a), make_request("pin")); check(pinned && pinned.value.as_text()->text == "pin", "pinned generation failed"); auto b = make_config("/async-b"); auto blocked = impl.generate_async(ConfigSource<ModelConfig>(b), make_request("after-unpin")); std::this_thread::sleep_for(std::chrono::milliseconds(40)); check(!blocked.is_done(), "pinned quota bypassed"); impl.unpin_model(a.path); check(blocked.wait_for(std::chrono::seconds(3)), "unpin did not wake generation"); auto unblocked = blocked.get(); check(unblocked && unblocked.value.as_text()->text == "after-unpin", "unblocked generation failed");
    MachinaConfig concurrent; concurrent.default_backends.llm = "mock"; concurrent.max_loaded_models = 0; concurrent.load_strategy = LoadStrategy::Concurrent; impl.configure(ConfigSource<MachinaConfig>(concurrent)); const auto loads = driver->state.loads.load(); impl.preload({ConfigSource<ModelConfig>(make_config("/pre-1")), ConfigSource<ModelConfig>(make_config("/pre-2"))}); check(driver->state.loads.load() == loads + 2, "concurrent preload failed"); impl.shutdown();
}
void test_preload_residency() {
    auto a = make_config("/preload-a"), b = make_config("/preload-b"); a.backend = "pool"; b.backend = "pool";
    { MachinaImpl impl; auto driver = std::make_shared<PoolDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "pool"; env.max_loaded_models = 1; env.load_strategy = LoadStrategy::Lazy; impl.configure(ConfigSource<MachinaConfig>(env)); impl.preload({ConfigSource<ModelConfig>(a), ConfigSource<ModelConfig>(b)}); check(driver->counters.loads.load() == 0 && driver->counters.live.load() == 0, "lazy preload loaded a model eagerly"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<PoolDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "pool"; env.max_loaded_models = 1; env.load_strategy = LoadStrategy::Sequential; impl.configure(ConfigSource<MachinaConfig>(env)); impl.preload({ConfigSource<ModelConfig>(a), ConfigSource<ModelConfig>(b)}); check(driver->counters.loads.load() == 2 && driver->counters.live.load() == 1, "sequential preload did not obey quota"); impl.preload({ConfigSource<ModelConfig>(b)}); check(driver->counters.loads.load() == 2 && driver->counters.live.load() == 1, "sequential preload reloaded the resident model"); impl.preload({ConfigSource<ModelConfig>(a)}); check(driver->counters.loads.load() == 3 && driver->counters.live.load() == 1, "sequential preload failed to replace the LRU model"); impl.shutdown(); check(driver->counters.live.load() == 0, "shutdown leaked a preloaded instance"); }
    { MachinaImpl impl; auto driver = std::make_shared<PoolDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "pool"; env.max_loaded_models = 1; env.max_queue_size = 2; env.queue_timeout_ms = 25; env.load_strategy = LoadStrategy::Sequential; impl.configure(ConfigSource<MachinaConfig>(env)); auto pinned = a; pinned.pin_in_memory = true; impl.preload({ConfigSource<ModelConfig>(pinned)}); impl.preload({ConfigSource<ModelConfig>(b)}); check(driver->counters.loads.load() == 1 && driver->counters.live.load() == 1, "preload bypassed a pinned model's quota slot"); impl.unpin_model(pinned.path); impl.preload({ConfigSource<ModelConfig>(b)}); check(driver->counters.loads.load() == 2 && driver->counters.live.load() == 1, "preload did not use quota after unpin"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<PoolDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "pool"; env.max_loaded_models = 0; env.load_strategy = LoadStrategy::Sequential; impl.configure(ConfigSource<MachinaConfig>(env)); auto failing = make_config("/preload-fail"); failing.backend = "pool"; failing.backend_options("pool")["load_fail"] = true; impl.preload({ConfigSource<ModelConfig>(failing)}); check(driver->counters.loads.load() == 1 && driver->counters.live.load() == 0, "preload load failure leaked an instance or escaped"); auto valid = make_config("/preload-fail"); valid.backend = "pool"; impl.preload({ConfigSource<ModelConfig>(valid)}); check(driver->counters.loads.load() == 2 && driver->counters.live.load() == 1, "valid preload did not recover after failed load"); impl.shutdown(); check(driver->counters.live.load() == 0, "shutdown leaked recovered preloaded instance"); }
    { MachinaImpl impl; auto driver = std::make_shared<PoolDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "pool"; env.max_loaded_models = 0; env.load_strategy = LoadStrategy::Concurrent; impl.configure(ConfigSource<MachinaConfig>(env)); impl.preload({ConfigSource<ModelConfig>(a), ConfigSource<ModelConfig>(b)}); check(driver->counters.loads.load() == 2 && driver->counters.live.load() == 2, "concurrent preload failed or lost a model"); impl.shutdown(); check(driver->counters.live.load() == 0, "concurrent preload shutdown leaked instances"); }
}
void test_batch(bool native, bool fallback) {
    MachinaImpl impl; auto driver = std::make_shared<MockDriver>(native, fallback); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; impl.configure(ConfigSource<MachinaConfig>(env)); BatchGenerateRequest batch; auto config = make_config(native ? "/native" : fallback ? "/fallback" : "/sequential"); batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("one")}); batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("two")}); std::vector<size_t> started; batch.on_event = [&](const GenerateEvent& event) { if (event.kind == EventKind::Started) started.push_back(event.batch_index); }; auto result = impl.generate_batch(batch);
    check(result && result.value.successful_count() == 2 && result.value.execution_groups_count == 1, "batch grouping/execution failed"); check(result.value.multi_seq_groups_count == (native && !fallback ? 1u : 0u), "native batch count wrong"); check(driver->state.batches == (native ? 1u : 0u) && driver->state.singles == ((!native || fallback) ? 2u : 0u), "batch dispatch counts wrong"); check(result.value.items[0].result.as_text()->text == "one" && result.value.items[1].result.as_text()->text == "two", "batch output mismatch"); if (fallback) check(started.size() == 2, "fallback lifecycle event count wrong"); impl.shutdown(); check(driver->state.shutdowns == 1, "driver shutdown missing");
}
void test_batch_regressions() {
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/batch-fail-fast"); BatchGenerateRequest batch; batch.fail_fast = true; batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("FAIL_EXEC")}); batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("skip")}); auto result = impl.generate_batch(batch); check(result && result.value.items[0].status == OperationStatus::ErrorInternal && result.value.items[1].result.finish_reason == FinishReason::Cancelled && driver->state.singles == 1, "non-native fail_fast failed"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(true); impl.register_driver(driver); MachinaConfig env; env.default_backends.embedding = "mock"; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/batch-dimension", Modality::Embedding); EmbeddingParams params; params.dimensions = 8; config.embedding = params; BatchGenerateRequest batch; batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("one")}); batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("two")}); auto result = impl.generate_batch(batch); check(result && result.value.items[0].status == OperationStatus::ErrorInvalidConfig && !result.value.items[0].error_message.empty(), "batch sink error lost"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(true); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/batch-preabort"); auto cancelled = make_request("cancelled"); cancelled.abort_signal = std::make_shared<std::atomic<bool>>(true); BatchGenerateRequest batch; batch.items.push_back({ConfigSource<ModelConfig>(config), cancelled}); batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("ok")}); std::vector<size_t> started; batch.on_event = [&](const GenerateEvent& event) { if (event.kind == EventKind::Started) started.push_back(event.batch_index); }; auto result = impl.generate_batch(batch); check(result && result.value.items[0].ok() && result.value.items[0].result.finish_reason == FinishReason::Cancelled && result.value.items[1].ok() && result.value.items[1].result.as_text()->text == "ok" && started.size() == 1 && started[0] == 1, "pre-aborted batch item emitted Started or failed"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(true); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/batch-chunks"); BatchGenerateRequest batch; batch.default_max_seq_per_context = 2; for (int i = 0; i < 5; ++i) batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("m" + std::to_string(i))}); auto result = impl.generate_batch(batch); check(result && result.value.successful_count() == 5 && result.value.multi_seq_groups_count == 1 && driver->state.batches == 3, "batch chunking failed"); std::lock_guard<std::mutex> lock(driver->state.mutex); check(driver->state.batch_sizes == std::vector<size_t>{2, 2, 1}, "chunk sizes were not 2,2,1"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(true); impl.register_driver(driver); MachinaConfig env; env.default_backends.embedding = "mock"; env.batch_pool.enabled = true; env.batch_pool.embedding_batch_size = 1; env.batch_pool.embedding_cache_size = 16; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/batch-embedding-cache", Modality::Embedding); auto seed = impl.generate(ConfigSource<ModelConfig>(config), make_request("cached")); check(seed && !seed.value.metrics.cache_hit, "embedding cache seed failed"); BatchGenerateRequest batch; batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("cached")}); batch.items.push_back({ConfigSource<ModelConfig>(config), make_request("fresh")}); auto result = impl.generate_batch(batch); check(result && result.value.successful_count() == 2 && result.value.items[0].result.metrics.cache_hit && !result.value.items[1].result.metrics.cache_hit && driver->state.batches == 1, "batch embedding cache behavior failed"); impl.shutdown(); }
}
void test_batch_pool_coalescing_and_shutdown() {
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(true, false, 15); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; env.batch_pool.enabled = true; env.batch_pool.llm_max_batch_size = 4; env.batch_pool.llm_coalesce_ms = 80; env.batch_pool.llm_max_seq_per_context = 4; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/pool-coalesce"); auto first = impl.generate_async(ConfigSource<ModelConfig>(config), make_request("p1")); auto second = impl.generate_async(ConfigSource<ModelConfig>(config), make_request("p2")); auto third = impl.generate_async(ConfigSource<ModelConfig>(config), make_request("p3")); second.cancel(); auto r1 = first.get(), r2 = second.get(), r3 = third.get(); check(r1 && r1.value.as_text()->text == "p1" && r2 && r2.value.finish_reason == FinishReason::Cancelled && r3 && r3.value.as_text()->text == "p3" && driver->state.batches.load() >= 1, "coalescing/per-item cancellation failed"); impl.shutdown(); }
    { MachinaImpl impl; auto driver = std::make_shared<MockDriver>(true, false, 40); impl.register_driver(driver); MachinaConfig env; env.default_backends.llm = "mock"; env.batch_pool.enabled = true; env.batch_pool.llm_max_batch_size = 2; env.batch_pool.llm_coalesce_ms = 60; impl.configure(ConfigSource<MachinaConfig>(env)); auto config = make_config("/pool-shutdown"); std::vector<GenerateHandle> handles; for (int i = 0; i < 6; ++i) handles.push_back(impl.generate_async(ConfigSource<ModelConfig>(config), make_request("q" + std::to_string(i)))); std::this_thread::sleep_for(std::chrono::milliseconds(20)); auto shutdown = std::async(std::launch::async, [&] { impl.shutdown(); }); check(shutdown.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "pool shutdown deadlocked"); shutdown.get(); for (auto& handle : handles) { check(handle.wait_for(std::chrono::seconds(3)), "pool request hung after shutdown"); auto result = handle.get(); check(result.status == OperationStatus::ErrorShutdown || (result.ok() && (result.value.finish_reason == FinishReason::Cancelled || result.value.finish_reason == FinishReason::EOG)), "unexpected pool shutdown result"); } }
}
void test_api() { Machina machina; auto id = machina.subscribe([](const GenerateEvent&) {}); check(id != 0, "subscribe failed"); machina.unsubscribe(id); check(machina.generate_batch(BatchGenerateRequest{}).status == OperationStatus::ErrorInvalidInput, "empty batch accepted"); machina.shutdown(); check(machina.generate(ConfigSource<ModelConfig>(ModelConfig{}), GenerateRequest{}).status == OperationStatus::ErrorShutdown, "shutdown API state wrong"); }
} // namespace
int main() {
    test_root = fs::temp_directory_path() / "machina-core-tests"; fs::remove_all(test_root); fs::create_directories(test_root);
    try { test_config_and_options(); test_prompt_cache(); test_stream_buffer(); test_model_pool(); test_event_pipeline_modalities(); test_orchestra_components(); test_async_cancel_and_residency_e2e(); test_preload_residency(); test_batch(true, false); test_batch(true, true); test_batch(false, false); test_batch_regressions(); test_batch_pool_coalescing_and_shutdown(); test_api(); }
    catch (const std::exception& error) { fs::remove_all(test_root); std::cerr << error.what() << '\n'; return 1; }
    fs::remove_all(test_root); std::cout << "PASS: machina_core_tests (zero-backend)\n"; return 0;
}
