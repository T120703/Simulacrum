#include "consilium/consilium.hpp"
#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace simulacrum::consilium;
namespace fs = std::filesystem;

namespace {

struct SingleSample { std::string text; std::string expected_intent; };
struct MultiSample { std::string text; std::vector<std::string> expected_intents; };
struct MatrixConfig {
    std::string name, example_prefix, query_prefix;
    bool centering = false;
    int mrl_dim = 0;
};
struct EvalMetrics {
    MatrixConfig cfg;
    bool ok = false;
    int tp_total = 0, tp_top1_correct = 0;
    float tp_min = 1.0f, tp_mean = 0.0f, fp_max = -1.0f;
    float separation = -2.0f, suggested_threshold = 0.35f;
    int multi_total = 0, multi_exact_hits = 0;
    double build_ms = 0.0, avg_query_ms = 0.0;
    std::vector<std::string> notes;
};

std::string find_embedding_source(int argc, char** argv) {
    if (argc > 1 && argv[1] && *argv[1] && fs::is_regular_file(argv[1])) return argv[1];
    for (const char* env : {"SIMULACRUM_CONSILIUM_EMB_CONFIG", "SIMULACRUM_CONSILIUM_EMB_MODEL",
                            "SIMULACRUM_LLAMA_EMB_MODEL"}) {
        if (const char* path = std::getenv(env); path && *path && fs::is_regular_file(path)) return path;
    }
    for (const auto& candidate : {
             "model/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
             "model/embeddinggemma-2-Q8_0/embeddinggemma-2-Q8_0.gguf",
             "/media/edelweiss/nvme/Documents/llm/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
             "/media/edelweiss/nvme/Documents/llm/Qwen3-Embedding-0.6B-Q8_0/Qwen3-Embedding-0.6B-Q8_0.gguf"}) {
        if (fs::is_regular_file(candidate)) return candidate;
    }
    return {};
}

std::string escape_json(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

std::string build_calibration_json(const MatrixConfig& cfg, float threshold) {
    std::ostringstream out;
    out << R"JSON({"schema_version":1,
      "preprocess":{"split":{"enabled":true,"delimiters":[";","?","!","\n",","],
        "connectors":["lalu","kemudian","dan","then"],"max_clauses":6,"min_clause_chars":2}},
      "embedding":{"centering":)JSON" << (cfg.centering ? "true" : "false")
      << R"JSON(,"example_prefix":")JSON" << escape_json(cfg.example_prefix)
      << R"JSON(","query_prefix":")JSON" << escape_json(cfg.query_prefix)
      << R"JSON(","mrl_dimension":)JSON" << cfg.mrl_dim
      << R"JSON(,"background_examples":["hari ini cuaca cerah","what is the weather today"]},
      "gates":[{"schema_version":1,"depth":0,"lane":"classification","mode":"semantic",
        "scoring":{"threshold":)JSON" << std::max(0.f,threshold)
      << R"JSON(,"top_k":6},"packs":["calibration"]}],
      "packs":[{"schema_version":1,"pack_id":"calibration"}],"records":[
      {"key":"intent.code_debug","pack_id":"calibration","threshold":0,"examples":["tolong debug bug di kode program","perbaiki compile error pada file cpp","fix the bug in this source code"]},
      {"key":"intent.memory_recall","pack_id":"calibration","threshold":0,"examples":["apa yang saya katakan sebelumnya","ulangi jawaban kamu tadi","what did I say earlier in our chat"]},
      {"key":"intent.cmd_pause","pack_id":"calibration","threshold":0,"examples":["tunda pekerjaan itu dulu","pause the active task for now"]},
      {"key":"intent.cmd_resume","pack_id":"calibration","threshold":0,"examples":["lanjutkan tugas yang tertunda tadi","resume the paused task"]},
      {"key":"intent.cmd_cancel","pack_id":"calibration","threshold":0,"examples":["batalkan tugas ini sekarang","cancel the current task"]},
      {"key":"intent.summarize","pack_id":"calibration","threshold":0,"examples":["buat ringkasan singkat dari hasil tadi","summarize the findings briefly"]}
      ]})JSON";
    return out.str();
}

const std::vector<SingleSample>& single_dataset() {
    static const std::vector<SingleSample> data = {
        {"tolong perbaiki error kode cpp ini", "intent.code_debug"},
        {"ada bug di CMakeLists.txt saat build", "intent.code_debug"},
        {"check why this module fails to compile", "intent.code_debug"},
        {"apa yang saya katakan tadi?", "intent.memory_recall"},
        {"tampilkan pesan saya sebelumnya", "intent.memory_recall"},
        {"remind me what I asked earlier", "intent.memory_recall"},
        {"tunda laporan itu dulu ya", "intent.cmd_pause"},
        {"hold on and pause the background job", "intent.cmd_pause"},
        {"lanjutkan pekerjaan yang tadi ditunda", "intent.cmd_resume"},
        {"continue the paused work now", "intent.cmd_resume"},
        {"batalkan pekerjaan itu saja", "intent.cmd_cancel"},
        {"abort and cancel that task", "intent.cmd_cancel"},
        {"apa intinya dari pembahasan tadi?", "intent.summarize"},
        {"give me a short summary", "intent.summarize"},
        {"halo apa kabar hari ini?", ""},
        {"cuaca di luar sangat panas sekali", ""},
        {"terima kasih banyak ya", ""},
        {"oke baiklah kalau begitu", ""},
        {"good morning have a nice day", ""},
        {"saya suka minum kopi di pagi hari", ""},
        {"berapa hasil dua tambah dua?", ""},
        {"ceritakan lelucon singkat tentang kucing", ""}
    };
    return data;
}

const std::vector<MultiSample>& multi_dataset() {
    static const std::vector<MultiSample> data = {
        {"tolong perbaiki error kode cpp ini, lalu apa yang saya katakan tadi?", {"intent.code_debug", "intent.memory_recall"}},
        {"tunda laporan itu dulu, lalu cek bug di CMakeLists.txt", {"intent.cmd_pause", "intent.code_debug"}},
        {"lanjutkan tugas tadi dan buat ringkasan singkatnya", {"intent.cmd_resume", "intent.summarize"}},
        {"terima kasih banyak, lalu tolong debug file main.cpp", {"intent.code_debug"}}
    };
    return data;
}

EvalMetrics evaluate_config(const intentio::EmbeddingAdapter::Ptr& adapter, const MatrixConfig& cfg) {
    EvalMetrics metrics;
    metrics.cfg = cfg;
    if (cfg.mrl_dim > 0 && adapter->dimension() > 0 && cfg.mrl_dim > adapter->dimension()) {
        metrics.notes.emplace_back("skipped: mrl_dim > adapter dim");
        return metrics;
    }
    auto definitions = std::make_shared<intentio::IntentDefinitionSet>(
        intentio::parse_definitions(build_calibration_json(cfg, -1.0f)));
    const auto build_start = std::chrono::steady_clock::now();
    auto retriever=std::make_shared<intentio::InMemoryIntentRetriever>(adapter,definitions->config);
    for(const auto& pack:definitions->packs){
        std::vector<intentio::IntentRecord> rows;
        for(const auto& record:definitions->records)if(record.pack_id==pack.pack_id)rows.push_back(record);
        retriever->upsert_group(pack,rows);
    }
    intentio::IntentRecognizer recognizer(retriever,definitions);
    metrics.build_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - build_start).count();

    double positive_score_sum = 0.0;
    double query_ms_sum = 0.0;
    const auto& singles = single_dataset();
    for (const auto& sample : singles) {
        const bool positive = !sample.expected_intent.empty();
        if (positive) ++metrics.tp_total;
        intentio::IntentQuery query;
        query.text = sample.text;
        const auto query_start=std::chrono::steady_clock::now();
        const auto result = recognizer.process(query);
        query_ms_sum += std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-query_start).count();
        if (!result.ok() || result.matches.empty()) {
            metrics.notes.push_back("empty matches for: " + sample.text);
            if (positive) metrics.tp_min = -1.0f;
            continue;
        }
        const auto& top = result.matches.front();
        if (!positive) {
            metrics.fp_max = std::max(metrics.fp_max, top.score);
            continue;
        }
        if (top.key == sample.expected_intent) ++metrics.tp_top1_correct;
        float expected_score = -1.0f;
        for (const auto& candidate : result.matches) {
            if (candidate.key == sample.expected_intent) {
                expected_score = candidate.score;
                break;
            }
        }
        metrics.tp_min = std::min(metrics.tp_min, expected_score);
        positive_score_sum += expected_score;
        if (top.key != sample.expected_intent) {
            std::ostringstream note;
            note << "miss '" << sample.text << "': got " << top.key << '(' << std::fixed
                 << std::setprecision(3) << top.score << "), expected " << sample.expected_intent
                 << '(' << expected_score << ')';
            metrics.notes.push_back(note.str());
        }
    }
    metrics.tp_mean = metrics.tp_total > 0
        ? static_cast<float>(positive_score_sum / static_cast<double>(metrics.tp_total)) : 0.0f;
    metrics.avg_query_ms = singles.empty() ? 0.0 : query_ms_sum / static_cast<double>(singles.size());
    metrics.separation = metrics.tp_min - metrics.fp_max;
    metrics.suggested_threshold = metrics.separation > 0.0f
        ? 0.5f * (metrics.tp_min + metrics.fp_max) : std::max(0.10f, metrics.fp_max + 0.03f);

    auto threshold_defs = std::make_shared<intentio::IntentDefinitionSet>(
        intentio::parse_definitions(build_calibration_json(cfg, metrics.suggested_threshold)));
    auto threshold_retriever=std::make_shared<intentio::InMemoryIntentRetriever>(adapter,threshold_defs->config);
    for(const auto& pack:threshold_defs->packs){
        std::vector<intentio::IntentRecord> rows;
        for(const auto& record:threshold_defs->records)if(record.pack_id==pack.pack_id)rows.push_back(record);
        threshold_retriever->upsert_group(pack,rows);
    }
    intentio::IntentRecognizer threshold_recognizer(threshold_retriever,threshold_defs);
    const auto& multis = multi_dataset();
    metrics.multi_total = static_cast<int>(multis.size());
    for (const auto& sample : multis) {
        intentio::IntentQuery query;
        query.text = sample.text;
        const auto result = threshold_recognizer.process(query);
        std::vector<std::string> predicted;
        for (const auto& unit : result.units) {
            for(const auto& match:unit.matches)if(match.accepted){
                if(std::find(predicted.begin(),predicted.end(),match.key)==predicted.end())predicted.push_back(match.key);
                break;
            }
        }
        if (predicted == sample.expected_intents) {
            ++metrics.multi_exact_hits;
        } else {
            std::ostringstream note;
            note << "multi mismatch on '" << sample.text << "' (got:";
            for (const auto& key : predicted) note << ' ' << key;
            note << ')';
            metrics.notes.push_back(note.str());
        }
    }
    metrics.ok = true;
    return metrics;
}

} // namespace

int main(int argc, char** argv) {
    const std::string source = find_embedding_source(argc, argv);
    if (source.empty()) {
        std::cerr << "Embedding model tidak ditemukan. Berikan path model/config atau set SIMULACRUM_CONSILIUM_EMB_MODEL.\n";
        return 2;
    }
    auto adapter = std::make_shared<runtime::MachinaEmbeddingAdapter>();
    if (!adapter->initialize(source)) {
        std::cerr << "Gagal menginisialisasi MachinaEmbeddingAdapter: " << source << '\n';
        return 1;
    }
    std::cout << "=== CONSILIUM EMBEDDING CALIBRATION PROBE ===\n"
              << "Model      : " << source << '\n'
              << "Dimension  : " << adapter->dimension() << '\n'
              << "Fingerprint: " << adapter->identity_fingerprint() << "\n\n";

    const std::vector<std::tuple<std::string, std::string, std::string>> prefixes = {
        {"plain", "", ""},
        {"sym_classification", "task: classification | query: {text}", "task: classification | query: {text}"},
        {"sym_similarity", "task: sentence similarity | query: {text}", "task: sentence similarity | query: {text}"},
        {"asym_title_cls", "title: none | text: {text}", "task: classification | query: {text}"}
    };
    const std::vector<bool> centerings = {false, true};
    const std::vector<int> dimensions = {0, 256, 128};
    // Prime Machina's embedding cache for every prompt before comparing latency.
    for (const auto& [name, example_prefix, query_prefix] : prefixes) {
        for (bool centering : centerings) {
            for (int dimension : dimensions) {
                if (dimension > 0 && dimension > adapter->dimension()) continue;
                (void)evaluate_config(adapter,
                    MatrixConfig{name, example_prefix, query_prefix, centering, dimension});
            }
        }
    }
    std::cout << "Latency below: warm-cache query latency after one matrix warm-up pass.\n\n";
    std::vector<EvalMetrics> results;
    for (const auto& [name, example_prefix, query_prefix] : prefixes) {
        for (bool centering : centerings) {
            for (int dimension : dimensions) {
                if (dimension > 0 && dimension > adapter->dimension()) continue;
                results.push_back(evaluate_config(adapter,
                    MatrixConfig{name, example_prefix, query_prefix, centering, dimension}));
            }
        }
    }

    std::cout << std::left << std::setw(23) << "Prefix" << std::setw(6) << "Ctr"
              << std::setw(7) << "MRL" << std::setw(9) << "Top1"
              << std::setw(9) << "TP_min" << std::setw(9) << "TP_avg"
              << std::setw(9) << "FP_max" << std::setw(9) << "Sep"
              << std::setw(9) << "Thr" << std::setw(9) << "Multi"
              << std::setw(9) << "ms/q" << std::setw(10) << "Build ms" << '\n'
              << std::string(117, '-') << '\n';
    const EvalMetrics* best = nullptr;
    auto rank = [](const EvalMetrics& item) {
        return static_cast<double>(item.tp_top1_correct) * 100.0 +
               static_cast<double>(item.multi_exact_hits) * 25.0 +
               static_cast<double>(item.separation) * 10.0;
    };
    for (const auto& item : results) {
        if (!item.ok) continue;
        std::cout << std::left << std::setw(23) << item.cfg.name
                  << std::setw(6) << (item.cfg.centering ? "on" : "off")
                  << std::setw(7) << (item.cfg.mrl_dim == 0 ? "full" : std::to_string(item.cfg.mrl_dim))
                  << std::setw(9) << (std::to_string(item.tp_top1_correct) + "/" + std::to_string(item.tp_total))
                  << std::fixed << std::setprecision(3)
                  << std::setw(9) << item.tp_min << std::setw(9) << item.tp_mean
                  << std::setw(9) << item.fp_max << std::setw(9) << item.separation
                  << std::setw(9) << item.suggested_threshold
                  << std::setw(9) << (std::to_string(item.multi_exact_hits) + "/" + std::to_string(item.multi_total))
                  << std::setprecision(1) << std::setw(9) << item.avg_query_ms
                  << std::setw(10) << item.build_ms << '\n';
        if (!best || rank(item) > rank(*best)) best = &item;
    }
    if (best) {
        std::cout << "\n=== BEST CANDIDATE SUMMARY ===\n"
                  << "Config: prefix=" << best->cfg.name
                  << ", centering=" << (best->cfg.centering ? "true" : "false")
                  << ", mrl=" << (best->cfg.mrl_dim == 0 ? "full" : std::to_string(best->cfg.mrl_dim))
                  << ", suggested_threshold=" << std::fixed << std::setprecision(3)
                  << best->suggested_threshold << ", build_ms=" << std::setprecision(1)
                  << best->build_ms << '\n';
        for (const auto& note : best->notes) std::cout << "  note: " << note << '\n';
    }
    adapter->shutdown();
    return best ? 0 : 1;
}
