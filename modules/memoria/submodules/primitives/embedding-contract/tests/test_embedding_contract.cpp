#include "memoria/embedding/embedding_adapter.hpp"
#include "memoria/embedding/fingerprint_guard.hpp"
#include "memoria/embedding/reranker_adapter.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace simulacrum::memoria;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class TestEmbedder final : public EmbeddingAdapter {
public:
    std::string last_text;
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    EmbeddingIdentityInfo identity() const override {
        EmbeddingIdentityInfo value;
        value.model_id = "embeddinggemma-2";
        value.model_version = "q8";
        value.dimension = 4;
        value.pooling = "mean";
        value.preprocessing_version = "v1";
        return value;
    }
    std::vector<float> embed(const std::string& text) override {
        last_text = text;
        return {3.0f, 4.0f, 5.0f, 6.0f};
    }
};

void test_prompts_and_mrl() {
    const auto profile = EmbeddingPromptProfile::embedding_gemma2(2);
    require(profile.format_document("body", "Title") == "title: Title | text: body", "document template");
    require(profile.format_document("body") == "title: none | text: body", "empty title fallback");
    const EmbeddingTask tasks[] = {EmbeddingTask::SearchResult, EmbeddingTask::QuestionAnswering,
        EmbeddingTask::FactChecking, EmbeddingTask::CodeRetrieval, EmbeddingTask::SentenceSimilarity,
        EmbeddingTask::Clustering, EmbeddingTask::Classification, EmbeddingTask::Custom};
    const char* labels[] = {"search result", "question answering", "fact checking", "code retrieval",
        "sentence similarity", "clustering", "classification", "custom instruction"};
    for (size_t i = 0; i < 7; ++i) {
        require(profile.format_query("q", tasks[i]) == std::string("task: ") + labels[i] + " | query: q",
                "official query task template");
    }
    require(profile.format_query("q", EmbeddingTask::Custom, "custom instruction") ==
            "task: custom instruction | query: q", "custom query instruction");
    const auto roundtrip = EmbeddingPromptProfile::from_json(profile.to_json());
    require(roundtrip.format_document("x", "y") == "title: y | text: x" && roundtrip.mrl_dimension == 2,
            "profile JSON round trip");
    const auto custom = EmbeddingPromptProfile::from_json(Json{
        {"preset", "custom"}, {"document_template", "D={title}:{text}"},
        {"query_templates", {{"search_result", "Q={query}"}}}, {"mrl_dimension", 0}});
    require(custom.format_document("t", "n") == "D=n:t" && custom.format_query("x") == "Q=x",
            "custom prompt profile");

    TestEmbedder embedder;
    embedder.set_prompt_profile(profile);
    const auto doc = embedder.embed_document("body", "Title");
    require(embedder.last_text == "title: Title | text: body", "adapter formats document input");
    require(doc.size() == 2 && std::fabs(doc[0] - 0.6f) < 1e-5f && std::fabs(doc[1] - 0.8f) < 1e-5f,
            "MRL truncation and L2 renormalization");
    const auto query = embedder.embed_query("question", EmbeddingTask::QuestionAnswering);
    require(embedder.last_text == "task: question answering | query: question" && query.size() == 2,
            "asymmetric query adapter");
    require(embedder.effective_dimension() == 2 && embedder.effective_identity().dimension == 2,
            "effective dimension reflects MRL");
    const auto batch = embedder.embed_document_batch({{"a", "A"}, {"b", "B"}});
    require(batch.size() == 2 && batch[0].size() == 2, "document batch path");
}

void test_fingerprint_and_rebuild() {
    const auto base = std::filesystem::temp_directory_path() / "memoria-fingerprint-contract";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base);
    FingerprintGuard guard(base.string());
    EmbeddingIdentityInfo identity;
    identity.model_id = "model";
    identity.model_version = "v1";
    identity.dimension = 4;
    identity.document_prompt_template = "title: {title} | text: {text}";
    identity.mrl_dimension = 2;
    const auto expected = FingerprintGuard::build_expected(identity, VectorPrecision::Float16,
        DistanceMetric::Cosine, {"fact", "decision", "fact"}, 1, "ready");
    require(guard.verify(expected).state == FingerprintCheckState::FreshDirectory, "fresh store state");
    require(guard.write_atomic(expected).ok(), "atomic manifest write");
    require(guard.verify(expected).state == FingerprintCheckState::Matched, "manifest matches");

    auto changed = identity;
    changed.document_prompt_template = "new prefix";
    auto shifted = FingerprintGuard::build_expected(changed, VectorPrecision::Float16,
        DistanceMetric::Cosine, {"decision", "fact"});
    const auto prefix_check = guard.verify(shifted);
    require(prefix_check.state == FingerprintCheckState::Mismatch &&
            prefix_check.detail.find("document_prompt_template") != std::string::npos,
            "document prefix change detected");
    changed = identity;
    changed.mrl_dimension = 3;
    shifted = FingerprintGuard::build_expected(changed, VectorPrecision::Float16,
        DistanceMetric::Cosine, {"decision", "fact"});
    const auto mrl_check = guard.verify(shifted);
    require(mrl_check.state == FingerprintCheckState::Mismatch &&
            mrl_check.detail.find("mrl_dimension") != std::string::npos, "MRL dimension change detected");

    require(guard.begin_rebuild(shifted, 2).ok(), "rebuild phase one");
    require(guard.verify(shifted).state == FingerprintCheckState::InterruptedRebuild,
            "in-progress rebuild detected after restart");
    require(guard.finish_rebuild(shifted, 2).ok(), "rebuild phase two");
    require(guard.verify(shifted).state == FingerprintCheckState::Matched, "rebuilt manifest matches");
    const auto space_a = FingerprintGuard::short_space_hash(identity, VectorPrecision::Float16, DistanceMetric::Cosine);
    const auto space_b = FingerprintGuard::short_space_hash(changed, VectorPrecision::Float16, DistanceMetric::Cosine);
    require(space_a.size() == 12 && space_a != space_b, "multi-space short hash differentiates identity");

    std::filesystem::remove(guard.manifest_path(), ec);
    std::filesystem::create_directories(guard.search_index_dir(), ec);
    { std::ofstream lexical(std::filesystem::path(guard.search_index_dir()) / "lexical_index.sqlite"); lexical << "lex"; }
    require(guard.verify(expected).state == FingerprintCheckState::FreshDirectory,
            "lexical-only index does not trigger missing vector manifest");
    { std::ofstream vector(std::filesystem::path(guard.search_index_dir()) / "vectors.bin"); vector << "v"; }
    require(guard.verify(expected).state == FingerprintCheckState::MissingOrCorrupted,
            "vector files without manifest are rejected");
    std::filesystem::remove_all(base, ec);
}
}

int main() {
    try {
        test_prompts_and_mrl();
        test_fingerprint_and_rebuild();
        std::cout << "[PASS] prompt profiles, adapters, MRL and fingerprint rebuild\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
