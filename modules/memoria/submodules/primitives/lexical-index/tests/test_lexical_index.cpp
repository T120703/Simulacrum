#include "memoria/lexical_index/lexical_index.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <unordered_set>

using namespace simulacrum::memoria;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct TempDb {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
        ("memoria-lex-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDb() { std::filesystem::create_directories(dir); }
    ~TempDb() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    std::string path() const { return (dir / "index.sqlite").string(); }
};

void tokenizer_extracts_identifiers_and_bilingual_terms() {
    const auto tokenized = LexicalIndex::tokenize_and_extract(
        "Gunakan RAM modul rag-store, snake_case, CamelCase, CODE42 v2.1, "
        "src/index.cpp dan \"quoted value\"",
        {"explicit_entity"});
    const std::unordered_set<std::string> ids(tokenized.hard_identifiers.begin(), tokenized.hard_identifiers.end());
    require(ids.count("camelcase") == 1, "CamelCase must be extracted before lowercase normalization");
    for (const auto& id : {"rag-store", "snake_case", "code42", "v2.1", "src/index.cpp", "explicit_entity"})
        require(ids.count(id) == 1, std::string("missing hard identifier: ") + id);
    require(std::find(tokenized.hard_identifiers.begin(), tokenized.hard_identifiers.end(), "quoted value") != tokenized.hard_identifiers.end(), "quoted literal not extracted");
    const std::unordered_set<std::string> terms(tokenized.terms.begin(), tokenized.terms.end());
    require(terms.count("camel") == 0, "lowercased camel case should remain a hard whole-token");
    require(terms.count("dan") == 0, "Indonesian stopword retained");
    require(terms.count("ram") == 1 && terms.count("RAM") == 0,
            "terms must be lowercased while preserving content terms");
}

void bm25_oov_near_miss_and_candidate_scoring() {
    TempDb db;
    LexicalIndex index;
    require(static_cast<bool>(index.open(db.path())), "open index");
    require(static_cast<bool>(index.upsert_document("one", "decision", "rag-store CODE42")), "insert one");
    require(static_cast<bool>(index.upsert_document("two", "audio", "audio codec pipeline")), "insert two");
    auto analysis = index.analyze_query("rag-store CODE43");
    require(static_cast<bool>(analysis), "analyze query");
    require(analysis.value.oov_identifiers.size() >= 1 && std::find(analysis.value.oov_identifiers.begin(), analysis.value.oov_identifiers.end(), "code43") != analysis.value.oov_identifiers.end(), "OOV identifier not detected");
    auto result = index.search_bm25("rag-store CODE43");
    require(static_cast<bool>(result), "search");
    require(!result.value.hits.empty() && result.value.hits.front().memory_id == "one", "near miss matched as exact identifier");
    require(result.value.hits.front().identifier_coverage < 1.0f, "identifier coverage should expose near miss");
    require(result.value.hits.front().bm25_normalized >= 0.0f && result.value.hits.front().bm25_normalized <= 1.0f, "normalized score out of range");
    LexicalQueryAnalysis candidate_analysis;
    auto candidates = index.score_candidates("rag-store CODE43", {"two", "one", "missing"}, &candidate_analysis);
    require(static_cast<bool>(candidates), "score candidates");
    require(candidates.value.size() == 2 && candidates.value.count("one") == 1 &&
            candidates.value.count("two") == 1 && candidates.value.count("missing") == 0,
            "candidate scoring should include each existing candidate and omit missing IDs");
    require(candidates.value.at("two").bm25_raw == 0.0f &&
            candidates.value.at("two").identifier_coverage == 0.0f,
            "candidate with no lexical overlap should receive an explicit zero score");
    require(candidate_analysis.has_oov_identifiers(), "candidate analysis omitted OOV");
}

void overwrite_delete_and_persistence() {
    TempDb db;
    {
        LexicalIndex index;
        require(static_cast<bool>(index.open(db.path())), "open index");
        require(static_cast<bool>(index.upsert_document("stable", "old-sector", "obsolete-token")), "insert initial");
        require(static_cast<bool>(index.upsert_document("stable", "new-sector", "fresh-token")), "overwrite document");
        require(index.document_count() == 1, "overwrite duplicated corpus row");
        auto old = index.search_bm25("obsolete");
        require(static_cast<bool>(old) && old.value.hits.empty(), "overwrite retained old terms");
        index.close();
    }
    {
        LexicalIndex reopened;
        require(static_cast<bool>(reopened.open(db.path())), "reopen index");
        require(reopened.document_count() == 1, "persistence lost document");
        auto fresh = reopened.search_bm25("fresh-token", {"new-sector"});
        require(static_cast<bool>(fresh) && fresh.value.hits.size() == 1 && fresh.value.hits.front().memory_id == "stable", "persisted document/sector unavailable");
        auto removed = reopened.remove_document("stable");
        require(static_cast<bool>(removed) && removed.value, "delete existing document");
        require(reopened.document_count() == 0, "delete did not update corpus count");
        auto after = reopened.search_bm25("fresh-token");
        require(static_cast<bool>(after) && after.value.hits.empty(), "delete retained terms");
    }
}
}

int main() {
    try {
        tokenizer_extracts_identifiers_and_bilingual_terms();
        bm25_oov_near_miss_and_candidate_scoring();
        overwrite_delete_and_persistence();
        std::cout << "[PASS] lexical index Phase 1B behavioral tests (3 cases)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}

