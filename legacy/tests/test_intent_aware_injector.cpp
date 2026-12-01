// tests/test_intent_aware_injector.cpp
// =============================================================================
// Test Suite untuk IntentAwareInjector dengan Model Embedding Sungguhan
// =============================================================================
// Menggunakan LlamaEmbeddingProvider + EmbeddingGemma 2 GGUF.
// Auto-detect path model dari lokasi default.
// Jika model tidak ditemukan, test real-model akan di-SKIP (bukan FAIL).
// =============================================================================

#include "llama-seed/core/intent_classifier.hpp"
#include "llama-seed/core/instruction_injector.hpp"
#include "llama-seed/core/intent_aware_injector.hpp"
#include "llama-seed/core/llama_embedding_provider.hpp"
#include "llama-seed/core/embedding_provider.hpp"
#include "runtime/backend.hpp"

#include <iostream>
#include <string>
#include <vector>
#include <cmath>
#include <functional>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cstdlib>

// =============================================================================
// TEST FRAMEWORK MINI
// =============================================================================
namespace test {

enum class TestStatus { Pass, Fail, Skip };

struct TestResult {
    int total = 0;
    int passed = 0;
    int failed = 0;
    int skipped = 0;
    std::vector<std::string> failures;
    std::vector<std::string> skips;
};

inline TestResult& result() {
    static TestResult r;
    return r;
}

inline void begin_suite(const std::string& name) {
    std::cout << "\n═══════════════════════════════════════════════════════════\n";
    std::cout << "  TEST SUITE: " << name << "\n";
    std::cout << "═══════════════════════════════════════════════════════════\n";
}

inline void begin_test(const std::string& name) {
    std::cout << "  ▶ " << name << " ... " << std::flush;
    result().total++;
}

inline void pass() {
    std::cout << "✅ PASS\n";
    result().passed++;
}

inline void skip(const std::string& reason) {
    std::cout << "⏭️  SKIP (" << reason << ")\n";
    result().skipped++;
    result().skips.push_back(reason);
}

inline void fail(const std::string& msg, const char* file, int line) {
    std::cout << "❌ FAIL\n";
    std::string detail = "    ↳ " + msg + " (at " + file + ":" + std::to_string(line) + ")";
    std::cout << detail << "\n";
    result().failed++;
    result().failures.push_back(detail);
}

inline void print_summary() {
    std::cout << "\n═══════════════════════════════════════════════════════════\n";
    std::cout << "  SUMMARY: " << result().passed << " passed, " 
              << result().skipped << " skipped, " 
              << result().failed << " failed (total: " << result().total << ")\n";
    if (!result().failures.empty()) {
        std::cout << "\n  FAILURES:\n";
        for (const auto& f : result().failures) {
            std::cout << "  " << f << "\n";
        }
    }
    if (!result().skips.empty()) {
        std::cout << "\n  SKIPPED:\n";
        for (const auto& s : result().skips) {
            std::cout << "  • " << s << "\n";
        }
    }
    std::cout << "═══════════════════════════════════════════════════════════\n\n";
}

} // namespace test

// =============================================================================
// ASSERTION MACROS
// =============================================================================
#define ASSERT_TRUE(cond) \
    do { if (!(cond)) { test::fail("ASSERT_TRUE failed: " #cond, __FILE__, __LINE__); return; } } while(0)

#define ASSERT_FALSE(cond) \
    do { if (cond) { test::fail("ASSERT_FALSE failed: " #cond, __FILE__, __LINE__); return; } } while(0)

#define ASSERT_EQ(a, b) \
    do { if ((a) != (b)) { \
        std::ostringstream oss; \
        oss << "ASSERT_EQ failed: " << (a) << " != " << (b); \
        test::fail(oss.str(), __FILE__, __LINE__); return; \
    } } while(0)

#define ASSERT_NEAR(a, b, eps) \
    do { if (std::abs((a) - (b)) > (eps)) { \
        std::ostringstream oss; \
        oss << "ASSERT_NEAR failed: " << (a) << " != " << (b) << " (eps=" << (eps) << ")"; \
        test::fail(oss.str(), __FILE__, __LINE__); return; \
    } } while(0)

#define ASSERT_GT(a, b) \
    do { if (!((a) > (b))) { \
        std::ostringstream oss; \
        oss << "ASSERT_GT failed: " << (a) << " <= " << (b); \
        test::fail(oss.str(), __FILE__, __LINE__); return; \
    } } while(0)

#define ASSERT_LT(a, b) \
    do { if (!((a) < (b))) { \
        std::ostringstream oss; \
        oss << "ASSERT_LT failed: " << (a) << " >= " << (b); \
        test::fail(oss.str(), __FILE__, __LINE__); return; \
    } } while(0)

#define ASSERT_GE(a, b) \
    do { if (!((a) >= (b))) { \
        std::ostringstream oss; \
        oss << "ASSERT_GE failed: " << (a) << " < " << (b); \
        test::fail(oss.str(), __FILE__, __LINE__); return; \
    } } while(0)

#define RUN_TEST(fn) \
    do { test::begin_test(#fn); fn(); \
         if (test::result().passed + test::result().failed + test::result().skipped == test::result().total) \
             test::pass(); \
    } while(0)

#define SKIP_TEST(reason) \
    do { test::skip(reason); return; } while(0)

// =============================================================================
// MODEL AUTO-DETECTION
// =============================================================================
namespace model_finder {

// Cari file GGUF embedding model dari berbagai lokasi
std::string find_embedding_model() {
    namespace fs = std::filesystem;
    
    // 1. Environment variable (prioritas tertinggi)
    if (const char* env = std::getenv("LLAMA_SEED_EMBED_MODEL")) {
        if (fs::exists(env)) {
            return env;
        }
    }
    
    // 2. Lokasi default
    std::vector<std::string> search_dirs = {
        "model",
        "./model",
        "../model",
        "/storage/emulated/0/Documents/LlamaSeed/model",
        "/sdcard/Documents/LlamaSeed/model"
    };
    
    for (const auto& dir : search_dirs) {
        if (!fs::exists(dir) || !fs::is_directory(dir)) continue;
        
        try {
            for (const auto& entry : fs::recursive_directory_iterator(dir)) {
                if (!entry.is_regular_file()) continue;
                auto path = entry.path();
                if (path.extension() != ".gguf") continue;
                
                std::string filename = path.filename().string();
                std::string lower = filename;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                
                // Cari file dengan kata "embed" di nama
                if (lower.find("embed") != std::string::npos) {
                    return path.string();
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "[ModelFinder] Error scanning " << dir << ": " << e.what() << "\n";
        }
    }
    
    return "";
}

} // namespace model_finder

// =============================================================================
// GLOBAL MODEL PROVIDER (Lazy initialization)
// =============================================================================
namespace global {

std::shared_ptr<llamaseed::LlamaEmbeddingProvider> g_provider;
std::string g_model_path;
bool g_initialized = false;

std::shared_ptr<llamaseed::LlamaEmbeddingProvider> get_provider() {
    if (!g_initialized) {
        g_initialized = true;
        g_model_path = model_finder::find_embedding_model();
        
        if (!g_model_path.empty()) {
            std::cout << "\n🔧 Loading embedding model: " << g_model_path << "\n";
            g_provider = std::make_shared<llamaseed::LlamaEmbeddingProvider>();
            if (!g_provider->initialize(g_model_path)) {
                std::cerr << "⚠️  Gagal load model embedding: " << g_model_path << "\n";
                g_provider.reset();
            } else {
                std::cout << "✅ Model loaded. Dimension: " 
                          << g_provider->embedding_dimension() << "\n";
            }
        } else {
            std::cout << "\n⚠️  Embedding model tidak ditemukan.\n";
            std::cout << "   Set environment variable LLAMA_SEED_EMBED_MODEL atau\n";
            std::cout << "   letakkan file .gguf (dengan 'embed' di nama) di folder 'model/'.\n";
        }
    }
    return g_provider;
}

bool has_real_model() {
    auto p = get_provider();
    return p && p->is_ready();
}

const std::string& model_path() {
    get_provider();  // ensure initialized
    return g_model_path;
}

} // namespace global

// =============================================================================
// SUITE 1: IntentClassifier dengan Model Sungguhan
// =============================================================================

void test_real_model_basic_embed() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    
    // Test embedding dasar
    auto emb1 = provider->embed("Halo, apa kabar?");
    auto emb2 = provider->embed("Hello, how are you?");
    auto emb3 = provider->embed("Angka acak: 42 17 99");
    
    ASSERT_FALSE(emb1.empty());
    ASSERT_FALSE(emb2.empty());
    ASSERT_FALSE(emb3.empty());
    
    // Dimension harus konsisten
    ASSERT_EQ(emb1.size(), emb2.size());
    ASSERT_EQ(emb1.size(), emb3.size());
    ASSERT_EQ(emb1.size(), static_cast<size_t>(provider->embedding_dimension()));
    
    // Vektor harus ternormalisasi (L2 norm ≈ 1.0)
    auto compute_norm = [](const std::vector<float>& v) {
        float sum = 0.0f;
        for (float x : v) sum += x * x;
        return std::sqrt(sum);
    };
    
    ASSERT_NEAR(compute_norm(emb1), 1.0f, 0.01f);
    ASSERT_NEAR(compute_norm(emb2), 1.0f, 0.01f);
}

void test_real_model_semantic_similarity() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    
    // Test: kalimat serupa harus memiliki cosine similarity tinggi
    auto emb_a = provider->embed("Kucing sedang tidur di sofa");
    auto emb_b = provider->embed("Seekor kucing tertidur di atas sofa");
    auto emb_c = provider->embed("Resep masakan padang enak");
    
    auto cosine = [](const std::vector<float>& a, const std::vector<float>& b) {
        float dot = 0, na = 0, nb = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            dot += a[i] * b[i];
            na += a[i] * a[i];
            nb += b[i] * b[i];
        }
        return dot / (std::sqrt(na) * std::sqrt(nb));
    };
    
    float sim_ab = cosine(emb_a, emb_b);  // Serupa
    float sim_ac = cosine(emb_a, emb_c);  // Berbeda
    
    std::cout << "\n    [sim_ab=" << sim_ab << ", sim_ac=" << sim_ac << "] ";
    
    // Kalimat serupa harus lebih mirip daripada kalimat berbeda
    ASSERT_GT(sim_ab, sim_ac);
    ASSERT_GT(sim_ab, 0.5f);  // Harus cukup tinggi
}

void test_real_model_multilingual() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    
    // EmbeddingGemma 2 mendukung 100+ bahasa
    auto emb_id = provider->embed("Apa penyebab aurora borealis?");
    auto emb_en = provider->embed("What causes the northern lights?");
    auto emb_unrelated = provider->embed("Resep nasi goreng spesial");
    
    auto cosine = [](const std::vector<float>& a, const std::vector<float>& b) {
        float dot = 0, na = 0, nb = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            dot += a[i] * b[i];
            na += a[i] * a[i];
            nb += b[i] * b[i];
        }
        return dot / (std::sqrt(na) * std::sqrt(nb));
    };
    
    float cross_lang = cosine(emb_id, emb_en);
    float unrelated = cosine(emb_id, emb_unrelated);
    
    std::cout << "\n    [cross_lang=" << cross_lang << ", unrelated=" << unrelated << "] ";
    
    // Cross-lingual similarity harus lebih tinggi daripada unrelated
    // (meskipun tidak setinggi monolingual)
    ASSERT_GT(cross_lang, unrelated);
}

void test_real_model_task_prefix() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    
    // Test task-steered representations (fitur EmbeddingGemma 2)
    auto emb_plain = provider->embed("Bagaimana cara membuat kopi?");
    auto emb_search = provider->embed("task: search result | query: Bagaimana cara membuat kopi?");
    auto emb_classify = provider->embed("task: classification | query: Bagaimana cara membuat kopi?");
    
    auto cosine = [](const std::vector<float>& a, const std::vector<float>& b) {
        float dot = 0, na = 0, nb = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            dot += a[i] * b[i];
            na += a[i] * a[i];
            nb += b[i] * b[i];
        }
        return dot / (std::sqrt(na) * std::sqrt(nb));
    };
    
    float sim_plain_search = cosine(emb_plain, emb_search);
    float sim_plain_classify = cosine(emb_plain, emb_classify);
    float sim_search_classify = cosine(emb_search, emb_classify);
    
    std::cout << "\n    [plain↔search=" << sim_plain_search 
              << ", plain↔classify=" << sim_plain_classify
              << ", search↔classify=" << sim_search_classify << "] ";
    
    // Prefix berbeda harus menghasilkan embedding yang berbeda
    // (tapi masih terkait karena konten dasar sama)
    ASSERT_LT(sim_search_classify, 0.99f);  // Tidak identik
    ASSERT_GT(sim_search_classify, 0.5f);   // Tapi masih terkait
}

void test_real_model_batch_embed() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    
    std::vector<std::string> texts = {
        "Halo dunia",
        "Selamat pagi",
        "Apa kabar?",
        "Sampai jumpa",
        "Terima kasih"
    };
    
    auto embeddings = provider->embed_batch(texts);
    
    ASSERT_EQ(embeddings.size(), texts.size());
    
    // Setiap embedding harus memiliki dimensi yang sama
    size_t expected_dim = provider->embedding_dimension();
    for (const auto& emb : embeddings) {
        ASSERT_EQ(emb.size(), expected_dim);
    }
    
    // Batch embedding harus konsisten dengan single embedding
    auto single_emb = provider->embed(texts[0]);
    auto cosine = [](const std::vector<float>& a, const std::vector<float>& b) {
        float dot = 0, na = 0, nb = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            dot += a[i] * b[i];
            na += a[i] * a[i];
            nb += b[i] * b[i];
        }
        return dot / (std::sqrt(na) * std::sqrt(nb));
    };
    
    float sim = cosine(single_emb, embeddings[0]);
    ASSERT_NEAR(sim, 1.0f, 0.001f);  // Harus identik
}

// =============================================================================
// SUITE 2: IntentClassifier dengan Model Sungguhan
// =============================================================================

void test_real_intent_classifier_register_search() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    llamaseed::IntentClassifier classifier(provider);
    
    // Register intents dengan contoh nyata
    classifier.register_intent("greeting", {
        "halo", "hai", "selamat pagi", "hi", "hello", "apa kabar"
    });
    classifier.register_intent("farewell", {
        "selamat tinggal", "bye", "sampai jumpa", "dadah", "see you"
    });
    classifier.register_intent("question", {
        "apa itu", "bagaimana cara", "mengapa", "kenapa", "siapa"
    });
    
    ASSERT_EQ(classifier.intent_count(), 3u);
    
    // Test search
    auto matches = classifier.search("halo apa kabar hari ini", 3);
    ASSERT_EQ(matches.size(), 3u);
    ASSERT_EQ(matches[0].key, "greeting");
    ASSERT_GT(matches[0].score, 0.5f);
    
    auto matches2 = classifier.search("bagaimana cara membuat kopi", 3);
    ASSERT_EQ(matches2[0].key, "question");
}

void test_real_intent_classifier_persistence() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    llamaseed::IntentClassifier classifier(provider);
    
    classifier.register_intent("test_intent_a", {"contoh alpha", "beta gamma"});
    classifier.register_intent("test_intent_b", {"delta epsilon"});
    
    // ✅ FIX: Gunakan path relatif (current directory)
    std::string path = "test_intents_real.bin";
    
    ASSERT_TRUE(classifier.save(path));
    
    // Load ke classifier baru
    llamaseed::IntentClassifier classifier2(provider);
    ASSERT_TRUE(classifier2.load(path));
    
    ASSERT_EQ(classifier2.intent_count(), 2u);
    ASSERT_TRUE(classifier2.has_intent("test_intent_a"));
    ASSERT_TRUE(classifier2.has_intent("test_intent_b"));
    
    // Search harus memberikan hasil yang sama
    auto matches1 = classifier.search("contoh alpha", 1);
    auto matches2 = classifier2.search("contoh alpha", 1);
    ASSERT_EQ(matches1[0].key, matches2[0].key);
    ASSERT_NEAR(matches1[0].score, matches2[0].score, 0.001f);
    
    // Cleanup
    std::filesystem::remove(path);
}

void test_real_intent_classifier_code_intent() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    llamaseed::IntentClassifier classifier(provider);
    
    // EmbeddingGemma 2 memiliki peningkatan 14% pada code tasks
    classifier.register_intent("code_help", {
        "debug kode ini",
        "perbaiki bug di fungsi",
        "optimasi algoritma berikut",
        "jelaskan error di baris ini"
    });
    classifier.register_intent("code_explain", {
        "apa itu recursion",
        "bagaimana cara kerja neural network",
        "jelaskan konsep OOP"
    });
    
    auto matches = classifier.search("tolong debug kode Python saya error di line 42", 2);
    ASSERT_FALSE(matches.empty());
    ASSERT_EQ(matches[0].key, "code_help");
    ASSERT_GT(matches[0].score, 0.4f);
}

// =============================================================================
// SUITE 3: InstructionInjector (Tidak butuh model)
// =============================================================================

void test_injector_register_and_inject() {
    llamaseed::InstructionInjector injector;
    
    injector.register_rule({
        .name = "always_on",
        .condition = [](const llamaseed::InjectionState&) { return true; },
        .instruction = [](const llamaseed::InjectionState&) { return "Instruksi selalu aktif"; },
        .priority = 100,
        .group = "prefix"
    });
    
    auto result = injector.inject("Halo", {});
    ASSERT_TRUE(result.find("Instruksi selalu aktif") != std::string::npos);
    ASSERT_TRUE(result.find("Halo") != std::string::npos);
}

void test_injector_conditional_rules() {
    llamaseed::InstructionInjector injector;
    
    injector.register_rule({
        .name = "high_context",
        .condition = [](const llamaseed::InjectionState& s) {
            return s.get_float("context_usage", 0.0f) > 80.0f;
        },
        .instruction = [](const llamaseed::InjectionState&) { return "Context penuh!"; },
        .priority = 100,
        .group = "prefix"
    });
    
    injector.register_rule({
        .name = "low_context",
        .condition = [](const llamaseed::InjectionState& s) {
            return s.get_float("context_usage", 0.0f) < 50.0f;
        },
        .instruction = [](const llamaseed::InjectionState&) { return "Context masih longgar"; },
        .priority = 100,
        .group = "prefix"
    });
    
    llamaseed::InjectionState state_high;
    state_high.set("context_usage", 90.0f);
    auto result_high = injector.inject("Query", state_high);
    ASSERT_TRUE(result_high.find("Context penuh!") != std::string::npos);
    ASSERT_TRUE(result_high.find("Context masih longgar") == std::string::npos);
    
    llamaseed::InjectionState state_low;
    state_low.set("context_usage", 30.0f);
    auto result_low = injector.inject("Query", state_low);
    ASSERT_TRUE(result_low.find("Context masih longgar") != std::string::npos);
}

void test_injector_max_active_rules() {
    llamaseed::InstructionInjector injector;
    
    llamaseed::InjectionConfig cfg;
    cfg.max_active_rules = 2;
    injector.set_config(cfg);
    
    for (int i = 0; i < 5; ++i) {
        std::string name = "rule_" + std::to_string(i);
        injector.register_rule({
            .name = name,
            .condition = [](const llamaseed::InjectionState&) { return true; },
            .instruction = [i](const llamaseed::InjectionState&) { 
                return "Instruksi " + std::to_string(i); 
            },
            .priority = 100 - i,
            .group = "prefix"
        });
    }
    
    auto result = injector.inject_detailed("Query", {});
    ASSERT_EQ(result.applied_rules.size(), 2u);
}

// =============================================================================
// SUITE 4: IntentAwareInjector Integration dengan Model Sungguhan
// =============================================================================

void test_real_intent_aware_injector_basic_flow() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    auto classifier = std::make_shared<llamaseed::IntentClassifier>(provider);
    auto injector = std::make_shared<llamaseed::InstructionInjector>();
    
    classifier->register_intent("question", {
        "apa itu", "bagaimana cara", "mengapa", "kenapa"
    });
    classifier->register_intent("command", {
        "tolong", "buatkan", "lakukan", "jalankan"
    });
    
    injector->register_rule({
        .name = "question_mode",
        .condition = [](const llamaseed::InjectionState& s) {
            return s.get_bool("has_intent_question", false);
        },
        .instruction = [](const llamaseed::InjectionState&) { 
            return "Mode pertanyaan: jelaskan dengan detail"; 
        },
        .priority = 100,
        .group = "prefix"
    });
    
    injector->register_rule({
        .name = "command_mode",
        .condition = [](const llamaseed::InjectionState& s) {
            return s.get_bool("has_intent_command", false);
        },
        .instruction = [](const llamaseed::InjectionState&) { 
            return "Mode perintah: langsung ke aksi"; 
        },
        .priority = 100,
        .group = "prefix"
    });
    
    llamaseed::IntentAwareInjector bridge(classifier, injector);
    bridge.set_min_confidence(0.3f);
    
    llamaseed::InjectionState base_state;
    auto result = bridge.process("apa itu machine learning?", base_state);
    
    ASSERT_TRUE(result.enabled);
    ASSERT_TRUE(result.final_user_message.find("Mode pertanyaan") != std::string::npos);
    ASSERT_FALSE(bridge.last_matches().empty());
    ASSERT_EQ(bridge.last_matches()[0].key, "question");
}

void test_real_intent_aware_injector_rag_filter() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    auto classifier = std::make_shared<llamaseed::IntentClassifier>(provider);
    auto injector = std::make_shared<llamaseed::InstructionInjector>();
    
    // ✅ PERBAIKAN 1: Tambah contoh yang LEBIH BERBEDA antar intent
    classifier->register_intent("user_query", {
        "apa yang saya katakan",
        "tampilkan pesan saya",
        "ingat kata-kata saya",
        "saya tadi bilang apa",
        "ulang perkataan saya",
        "apa pertanyaan saya"
    });
    classifier->register_intent("assistant_response", {
        "apa jawaban kamu",
        "tampilkan responsmu",
        "ulangi jawabanmu",
        "kamu bilang apa tadi",
        "jelaskan lagi jawabanmu",
        "apa yang kamu jawab"
    });
    
    // ✅ PERBAIKAN 2: Mapper hanya gunakan TOP-1 match (lebih deterministik)
    bool mapper_called = false;
    llamaseed::IntentAwareInjector bridge(classifier, injector);
    bridge.set_min_confidence(0.3f);
    bridge.set_intent_mapper([&mapper_called](const std::vector<llamaseed::IntentMatch>& matches,
                                               llamaseed::InjectionState& state) {
        mapper_called = true;
        
        // ✅ HANYA gunakan top-1 match (highest score)
        if (!matches.empty() && matches[0].score > 0.3f) {
            const auto& top_match = matches[0];
            std::cout << "\n    [Mapper] Top intent: " << top_match.key 
                      << " (score: " << top_match.score << ")\n";
            
            if (top_match.key == "user_query") {
                state.set("rag_role_filter", "user");
            } else if (top_match.key == "assistant_response") {
                state.set("rag_role_filter", "assistant");
            }
        }
    });
    
    // Test 1: Query tentang pesan user
    std::cout << "\n[TEST 1] Query: 'apa yang saya katakan tadi?'\n";
    auto result1 = bridge.process("apa yang saya katakan tadi?", {});
    
    std::cout << "    [Debug] Last matches:\n";
    for (const auto& m : bridge.last_matches()) {
        std::cout << "    [Debug]   " << m.key << " (score: " << m.score << ")\n";
    }
    
    ASSERT_TRUE(mapper_called);
    ASSERT_EQ(bridge.last_state().get_string("rag_role_filter"), "user");
    
    // ✅ PERBAIKAN 3: Query kedua LEBIH SPESIFIK untuk assistant
    mapper_called = false;
    std::cout << "\n[TEST 2] Query: 'ulangi jawabanmu tentang AI'\n";
    auto result2 = bridge.process("ulangi jawabanmu tentang AI", {});  // ← Lebih spesifik
    
    std::cout << "    [Debug] Last matches:\n";
    for (const auto& m : bridge.last_matches()) {
        std::cout << "    [Debug]   " << m.key << " (score: " << m.score << ")\n";
    }
    
    ASSERT_TRUE(mapper_called);
    ASSERT_EQ(bridge.last_state().get_string("rag_role_filter"), "assistant");
}

void test_real_intent_aware_injector_diagnostics() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    auto classifier = std::make_shared<llamaseed::IntentClassifier>(provider);
    auto injector = std::make_shared<llamaseed::InstructionInjector>();
    
    classifier->register_intent("test_intent", {"test", "testing", "uji coba"});
    
    llamaseed::IntentAwareInjector bridge(classifier, injector);
    bridge.set_min_confidence(0.3f);
    bridge.set_intent_top_k(3);
    
    auto result = bridge.process("test query untuk diagnostics", {});
    
    ASSERT_FALSE(bridge.last_matches().empty());
    ASSERT_EQ(bridge.last_matches()[0].key, "test_intent");
    ASSERT_GT(bridge.last_matches()[0].score, 0.0f);
    
    const auto& state = bridge.last_state();
    ASSERT_TRUE(state.has("intent_primary"));
    ASSERT_TRUE(state.has("intent_confidence"));
    ASSERT_EQ(state.get_string("intent_primary"), "test_intent");
}

void test_real_intent_aware_injector_mapper_invocation() {
    if (!global::has_real_model()) {
        SKIP_TEST("Model embedding tidak tersedia");
    }
    
    auto provider = global::get_provider();
    auto classifier = std::make_shared<llamaseed::IntentClassifier>(provider);
    auto injector = std::make_shared<llamaseed::InstructionInjector>();
    
    classifier->register_intent("test_intent", {"test query", "testing"});
    
    bool mapper_called = false;
    llamaseed::IntentAwareInjector bridge(classifier, injector);
    bridge.set_min_confidence(0.3f);
    bridge.set_intent_mapper([&mapper_called](const std::vector<llamaseed::IntentMatch>& matches,
                                               llamaseed::InjectionState& state) {
        mapper_called = true;
        if (!matches.empty() && matches[0].score > 0.3f) {
            state.set("test_flag", "mapper_executed");
        }
    });
    
    auto result = bridge.process("test query untuk mapper", {});
    
    ASSERT_TRUE(mapper_called);
    ASSERT_EQ(bridge.last_state().get_string("test_flag"), "mapper_executed");
}

// =============================================================================
// MAIN
// =============================================================================
int main() {
    // Initialize llama backend
    agent::runtime::LlamaBackend::initialize();
    
    std::cout << "\n";
    std::cout << "╔═══════════════════════════════════════════════════════════╗\n";
    std::cout << "║   IntentAwareInjector Test Suite                          ║\n";
    std::cout << "║   Using LlamaEmbeddingProvider + EmbeddingGemma 2 GGUF    ║\n";
    std::cout << "╚═══════════════════════════════════════════════════════════╝\n";
    
    // Pre-load model
    std::cout << "\n🔍 Searching for embedding model...\n";
    std::string model_path = global::model_path();
    if (model_path.empty()) {
        std::cout << "⚠️  No embedding model found. Real-model tests will be SKIPPED.\n";
        std::cout << "   To enable: set LLAMA_SEED_EMBED_MODEL=/path/to/model.gguf\n";
    } else {
        std::cout << "✅ Found: " << model_path << "\n";
    }
    
    // SUITE 1: Real Model - Basic Embedding
    test::begin_suite("Real Model: Basic Embedding");
    RUN_TEST(test_real_model_basic_embed);
    RUN_TEST(test_real_model_semantic_similarity);
    RUN_TEST(test_real_model_multilingual);
    RUN_TEST(test_real_model_task_prefix);
    RUN_TEST(test_real_model_batch_embed);
    
    // SUITE 2: Real Model - IntentClassifier
    test::begin_suite("Real Model: IntentClassifier");
    RUN_TEST(test_real_intent_classifier_register_search);
    RUN_TEST(test_real_intent_classifier_persistence);
    RUN_TEST(test_real_intent_classifier_code_intent);
    
    // SUITE 3: InstructionInjector (no model needed)
    test::begin_suite("InstructionInjector (No Model)");
    RUN_TEST(test_injector_register_and_inject);
    RUN_TEST(test_injector_conditional_rules);
    RUN_TEST(test_injector_max_active_rules);
    
    // SUITE 4: Real Model - IntentAwareInjector Integration
    test::begin_suite("Real Model: IntentAwareInjector Integration");
    RUN_TEST(test_real_intent_aware_injector_basic_flow);
    RUN_TEST(test_real_intent_aware_injector_rag_filter);
    RUN_TEST(test_real_intent_aware_injector_diagnostics);
    RUN_TEST(test_real_intent_aware_injector_mapper_invocation);
    
    // Summary
    test::print_summary();
    
    return test::result().failed > 0 ? 1 : 0;
}