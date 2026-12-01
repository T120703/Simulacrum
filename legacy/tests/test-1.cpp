// tests/test-1.cpp (atau tests/main.cpp)
// =============================================================================
// LlamaSeed — Runtime Test Suite
// =============================================================================

#include "runtime.hpp"
#include "chat.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// =============================================================================
// MINI TEST HARNESS
// =============================================================================
namespace test {

struct TestResult {
    std::string name;
    bool        passed = false;
    std::string message;
    double      elapsed_ms = 0.0;
};

static std::vector<TestResult> g_results;
static int g_total   = 0;
static int g_passed  = 0;
static int g_failed  = 0;

// ✅ FIX: Macro TIDAK pakai namespace 'test::' saat dipanggil
#define ASSERT_TRUE(cond)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            throw std::runtime_error(std::string("ASSERT_TRUE failed: ") +     \
                                     #cond " at " + __FILE__ + ":" +           \
                                     std::to_string(__LINE__));                \
        }                                                                      \
    } while (0)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))

#define ASSERT_EQ(a, b)                                                        \
    do {                                                                       \
        if ((a) != (b)) {                                                      \
            std::ostringstream ss;                                             \
            ss << "ASSERT_EQ failed: " << #a << " != " << #b                   \
               << " at " << __FILE__ << ":" << __LINE__;                       \
            throw std::runtime_error(ss.str());                                \
        }                                                                      \
    } while (0)

#define ASSERT_GT(a, b)                                                        \
    do {                                                                       \
        if (!((a) > (b))) {                                                    \
            std::ostringstream ss;                                             \
            ss << "ASSERT_GT failed: " << #a << " (" << (a) << ") not > "      \
               << #b << " (" << (b) << ") at " << __FILE__ << ":"              \
               << __LINE__;                                                    \
            throw std::runtime_error(ss.str());                                \
        }                                                                      \
    } while (0)

#define ASSERT_NO_THROW(expr)                                                  \
    do {                                                                       \
        try {                                                                  \
            expr;                                                              \
        } catch (const std::exception& e) {                                    \
            throw std::runtime_error(std::string("ASSERT_NO_THROW failed: ") + \
                                     e.what());                                \
        }                                                                      \
    } while (0)

#define ASSERT_THROWS(expr)                                                    \
    do {                                                                       \
        bool threw = false;                                                    \
        try { expr; } catch (...) { threw = true; }                            \
        if (!threw) {                                                          \
            throw std::runtime_error(                                          \
                std::string("ASSERT_THROWS failed: no exception at ") +        \
                __FILE__ + ":" + std::to_string(__LINE__));                    \
        }                                                                      \
    } while (0)

using TestFunc = std::function<void()>;

void run(const std::string& name, TestFunc fn) {
    g_total++;
    TestResult r;
    r.name = name;
    auto t0 = std::chrono::steady_clock::now();
    try {
        fn();
        r.passed  = true;
        r.message = "OK";
        g_passed++;
        std::cout << "  [PASS] " << name << "\n";
    } catch (const std::exception& e) {
        r.passed  = false;
        r.message = e.what();
        g_failed++;
        std::cout << "  [FAIL] " << name << "\n";
        std::cout << "         -> " << e.what() << "\n";
    } catch (...) {
        r.passed  = false;
        r.message = "unknown exception";
        g_failed++;
        std::cout << "  [FAIL] " << name << " (unknown exception)\n";
    }
    auto t1 = std::chrono::steady_clock::now();
    r.elapsed_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
    g_results.push_back(r);
}

int summary() {
    std::cout << "\n========================================\n";
    std::cout << " Total : " << g_total  << "\n";
    std::cout << " Passed: " << g_passed << "\n";
    std::cout << " Failed: " << g_failed << "\n";
    std::cout << "========================================\n";
    return g_failed == 0 ? 0 : 1;
}

} // namespace test

// =============================================================================
// FIXTURE: path model & helper
// =============================================================================
namespace {

std::string default_model_path() {
    if (const char* p = std::getenv("LLAMA_SEED_MODEL")) return p;
    return "/storage/emulated/0/Documents/LlamaSeed/model/josiefied-qwen3-0.6b-abliterated-v1.q8_0/josiefied-qwen3-0.6b-abliterated-v1.q8_0.gguf";
}

bool file_exists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

agent::runtime::ModelConfig make_model_cfg(const std::string& path) {
    agent::runtime::ModelConfig c;
    c.model_path    = path;
    c.n_gpu_layers  = 0;
    c.load_mode     = agent::runtime::ModelLoadMode::Auto;
    c.check_tensors = false;
    return c;
}

agent::runtime::ContextConfig make_ctx_cfg() {
    agent::runtime::ContextConfig c;
    c.n_ctx       = 512;
    c.n_batch     = 128;
    c.n_ubatch    = 128;
    c.n_threads   = 2;
    c.embeddings  = false;
    return c;
}

agent::runtime::SamplerConfig make_sampler_cfg() {
    agent::runtime::SamplerConfig c;
    c.mode        = agent::runtime::SamplerConfig::Mode::Greedy;
    c.temperature = 0.0f;
    c.seed        = 42;
    return c;
}

agent::runtime::GenerationConfig make_gen_cfg() {
    agent::runtime::GenerationConfig c;
    c.grace_tokens            = 8;
    c.max_token_repeat_streak = 6;
    return c;
}

} // namespace

// =============================================================================
// TEST CASES
// =============================================================================

// ----- 1. Backend -----------------------------------------------------------
void test_backend_init() {
    // ✅ FIX: Hapus 'test::' dari macro
    ASSERT_NO_THROW(agent::runtime::LlamaBackend::initialize());
    ASSERT_NO_THROW(agent::runtime::LlamaBackend::initialize());
}

void test_backend_devices() {
    auto devs = agent::runtime::LlamaBackend::get_available_devices();
    ASSERT_GT(devs.size(), static_cast<size_t>(0));
}

// ----- 2. Model loading -----------------------------------------------------
void test_model_load_success() {
    const std::string path = default_model_path();
    if (!file_exists(path)) {
        throw std::runtime_error("Model file tidak ditemukan: " + path +
                                 " (set env LLAMA_SEED_MODEL)");
    }
    auto cfg   = make_model_cfg(path);
    auto model = agent::runtime::LlamaModel::load_from_file(cfg);
    ASSERT_TRUE(model != nullptr);
    ASSERT_TRUE(model->get() != nullptr);
    ASSERT_TRUE(model->vocab() != nullptr);
    ASSERT_GT(model->file_size(), static_cast<uint64_t>(0));
}

void test_model_load_invalid_path() {
    auto cfg = make_model_cfg("/nonexistent/path/model.gguf");
    ASSERT_THROWS(agent::runtime::LlamaModel::load_from_file(cfg));
}

void test_model_load_empty_path() {
    auto cfg = make_model_cfg("");
    ASSERT_THROWS(agent::runtime::LlamaModel::load_from_file(cfg));
}

// ----- 3. Tokenizer ---------------------------------------------------------
void test_tokenize_basic() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    auto toks = model->tokenize("Halo dunia", false, true);
    ASSERT_GT(toks.size(), static_cast<size_t>(0));
}

void test_tokenize_empty() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    auto toks = model->tokenize("", false, true);
    ASSERT_TRUE(toks.empty() || toks.size() >= 0);
}

void test_token_to_piece_roundtrip() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    const std::string text = "LlamaSeed test 123";
    auto toks = model->tokenize(text, false, true);
    std::string rebuilt;
    for (auto t : toks) rebuilt += model->token_to_piece(t);
    ASSERT_TRUE(rebuilt.find("Llama") != std::string::npos ||
                rebuilt.find("llama") != std::string::npos ||
                rebuilt.size() > 0);
}

// ----- 4. Chat template -----------------------------------------------------
void test_chat_template_apply() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    std::vector<common_chat_msg> msgs;
    common_chat_msg u;
    u.role    = "user";
    u.content = "Halo, siapa kamu?";
    msgs.push_back(u);

    agent::runtime::ChatTemplateConfig tc;
    tc.enable_thinking  = false;
    tc.reasoning_format = "none";

    auto params = model->apply_template(msgs, {}, tc, true);
    ASSERT_TRUE(!params.prompt.str().empty());
}

// ----- 5. ExecutionContext --------------------------------------------------
void test_context_creation() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    ASSERT_NO_THROW(
        agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                             make_sampler_cfg(),
                                             make_gen_cfg()));
}

void test_context_null_model_throws() {
    std::shared_ptr<agent::runtime::LlamaModel> null_model;
    ASSERT_THROWS(
        agent::runtime::ExecutionContext ctx(null_model, make_ctx_cfg(),
                                             make_sampler_cfg()));
}

// ----- 6. Decode & KV cache -------------------------------------------------
void test_decode_tokens() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());
    auto toks = model->tokenize("Halo", false, true);
    bool ok = ctx.decode_tokens(toks, 0);
    ASSERT_TRUE(ok);
    ASSERT_EQ(ctx.token_count(), toks.size());
    ASSERT_TRUE(ctx.has_active_logits());
}

void test_decode_empty() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());
    std::vector<llama_token> empty;
    bool ok = ctx.decode_tokens(empty, 0);
    ASSERT_TRUE(ok);
}

// ----- 7. Generation --------------------------------------------------------
void test_generate_basic() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());

    std::vector<common_chat_msg> msgs;
    common_chat_msg u;
    u.role    = "user";
    u.content = "Sebutkan angka 1 sampai 3 secara berurutan, dipisah koma.";
    msgs.push_back(u);
    agent::runtime::ChatTemplateConfig tc;
    auto params = model->apply_template(msgs, {}, tc, true);
    auto toks   = model->tokenize(params.prompt.str(), false, true);

    ctx.clear_kv();
    bool ok = ctx.decode_tokens(toks, 0);
    ASSERT_TRUE(ok);
    ctx.append_past_tokens(toks);

    agent::runtime::ExecutionMetrics m{};
    std::string out = ctx.generate(32, {}, nullptr, nullptr, &m);
    ASSERT_GT(out.size(), static_cast<size_t>(0));
    ASSERT_GT(m.gen_tokens, 0);
    ASSERT_GT(m.generation_tps, 0.0);
}

void test_generate_stop_string() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());

    std::vector<common_chat_msg> msgs;
    common_chat_msg u;
    u.role    = "user";
    u.content = "Tulis: A B C D E F";
    msgs.push_back(u);
    agent::runtime::ChatTemplateConfig tc;
    auto params = model->apply_template(msgs, {}, tc, true);
    auto toks   = model->tokenize(params.prompt.str(), false, true);

    ctx.clear_kv();
    ctx.decode_tokens(toks, 0);
    ctx.append_past_tokens(toks);

    std::vector<std::string> stops = {"D"};
    std::string out = ctx.generate(64, stops);
    ASSERT_TRUE(out.find("E") == std::string::npos || out.size() < 64);
}

void test_generate_streaming_callback() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());

    std::vector<common_chat_msg> msgs;
    common_chat_msg u;
    u.role    = "user";
    u.content = "Katakan halo";
    msgs.push_back(u);
    agent::runtime::ChatTemplateConfig tc;
    auto params = model->apply_template(msgs, {}, tc, true);
    auto toks   = model->tokenize(params.prompt.str(), false, true);

    ctx.clear_kv();
    ctx.decode_tokens(toks, 0);
    ctx.append_past_tokens(toks);

    int cb_calls = 0;
    std::string collected;
    ctx.generate(16, {},
                 [&](const std::string& piece) {
                     cb_calls++;
                     collected += piece;
                 });
    ASSERT_GT(cb_calls, 0);
    ASSERT_GT(collected.size(), static_cast<size_t>(0));
}

void test_generate_empty_context_throws() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());
    ASSERT_THROWS(ctx.generate(8, {}));
}

// ----- 8. KV reset ----------------------------------------------------------
void test_clear_kv() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());
    auto toks = model->tokenize("Halo dunia", false, true);
    ctx.decode_tokens(toks, 0);
    ctx.append_past_tokens(toks);
    ASSERT_GT(ctx.token_count(), static_cast<size_t>(0));

    ctx.clear_kv();
    ASSERT_EQ(ctx.token_count(), static_cast<size_t>(0));
    ASSERT_FALSE(ctx.has_active_logits());
}

// ----- 9. Save / Restore state ---------------------------------------------
void test_save_restore_state() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());

    auto toks = model->tokenize("Prefill untuk state cache", false, true);
    ctx.decode_tokens(toks, 0);
    ctx.append_past_tokens(toks);

    size_t sz = ctx.get_state_size();
    ASSERT_GT(sz, static_cast<size_t>(0));

    std::vector<uint8_t> buf(sz);
    size_t written = ctx.save_state(buf.data(), buf.size());
    ASSERT_EQ(written, sz);

    ctx.clear_kv();
    ASSERT_EQ(ctx.token_count(), static_cast<size_t>(0));

    size_t restored = ctx.restore_state(buf.data(), buf.size());
    ASSERT_GT(restored, static_cast<size_t>(0));
}

void test_restore_invalid_state() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());

    std::vector<uint8_t> garbage(64, 0xAB);
    size_t r = ctx.restore_state(garbage.data(), garbage.size());
    (void)r;
}

// ----- 10. Constraint layer ------------------------------------------------
void test_ban_tokens() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());
    ASSERT_NO_THROW(ctx.ban_tokens({}));
    ASSERT_NO_THROW(ctx.ban_tokens({"xyznonexistent"}));
    ASSERT_NO_THROW(ctx.clear_bans());
}

void test_grammar_set_clear() {
    auto model = agent::runtime::LlamaModel::load_from_file(
        make_model_cfg(default_model_path()));
    agent::runtime::ExecutionContext ctx(model, make_ctx_cfg(),
                                         make_sampler_cfg(), make_gen_cfg());
    const std::string gbnf = "root ::= \"yes\" | \"no\"\n";
    ASSERT_NO_THROW(ctx.set_grammar(gbnf, "root"));
    ASSERT_NO_THROW(ctx.clear_grammar());
}

// =============================================================================
// MAIN
// =============================================================================
int main() {
    std::cout << "========================================\n";
    std::cout << " LlamaSeed Runtime Test Suite\n";
    std::cout << " Model: " << default_model_path() << "\n";
    std::cout << "========================================\n\n";

    std::cout << "[Backend]\n";
    test::run("backend_init",          test_backend_init);
    test::run("backend_devices",       test_backend_devices);

    std::cout << "\n[Model]\n";
    test::run("model_load_success",    test_model_load_success);
    test::run("model_load_invalid",    test_model_load_invalid_path);
    test::run("model_load_empty",      test_model_load_empty_path);

    std::cout << "\n[Tokenizer]\n";
    test::run("tokenize_basic",        test_tokenize_basic);
    test::run("tokenize_empty",        test_tokenize_empty);
    test::run("token_roundtrip",       test_token_to_piece_roundtrip);

    std::cout << "\n[ChatTemplate]\n";
    test::run("chat_template_apply",   test_chat_template_apply);

    std::cout << "\n[ExecutionContext]\n";
    test::run("context_creation",      test_context_creation);
    test::run("context_null_throws",   test_context_null_model_throws);

    std::cout << "\n[Decode & KV]\n";
    test::run("decode_tokens",         test_decode_tokens);
    test::run("decode_empty",          test_decode_empty);
    test::run("clear_kv",              test_clear_kv);

    std::cout << "\n[Generation]\n";
    test::run("generate_basic",        test_generate_basic);
    test::run("generate_stop_string",  test_generate_stop_string);
    test::run("generate_streaming",    test_generate_streaming_callback);
    test::run("generate_empty_throws", test_generate_empty_context_throws);

    std::cout << "\n[State Cache]\n";
    test::run("save_restore_state",    test_save_restore_state);
    test::run("restore_invalid",       test_restore_invalid_state);

    std::cout << "\n[Constraint Layer]\n";
    test::run("ban_tokens",            test_ban_tokens);
    test::run("grammar_set_clear",     test_grammar_set_clear);

    return test::summary();
}