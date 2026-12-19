#include "agent/pipeline/memory_activation_bridge.hpp"
#include "cognitive/cognitive_core.hpp"
#include "memory/memory_config.hpp"
#include "memory/memory_store.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace simulacrum;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("E2E GAGAL: " + message);
}

struct TempDir {
    fs::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::absolute(fs::temp_directory_path()) / ("simulacrum-e2e-" + std::to_string(tick));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

class E2eMockEmbedder final : public memory::MemoryEmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    memory::EmbeddingIdentityInfo identity() const override {
        return {"e2e-mock", "v1", 4, "mean", true, "pre1"};
    }
    std::vector<float> embed(const std::string& text) override {
        std::string normalized = text;
        for (char& c : normalized)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> vector(4, 0.05f);
        if (normalized.find("ram") != std::string::npos ||
            normalized.find("config") != std::string::npos ||
            normalized.find("sequential") != std::string::npos) vector[0] += 1.0f;
        if (normalized.find("gagal") != std::string::npos ||
            normalized.find("hipotesis") != std::string::npos ||
            normalized.find("hambatan") != std::string::npos) vector[1] += 1.0f;
        if (normalized.find("prosedur") != std::string::npos ||
            normalized.find("berhasil") != std::string::npos ||
            normalized.find("fs_read") != std::string::npos) vector[2] += 1.0f;
        if (normalized.find("hapus") != std::string::npos ||
            normalized.find("delete") != std::string::npos ||
            normalized.find("dilarang") != std::string::npos) vector[3] += 1.0f;
        float norm = 0.0f;
        for (float value : vector) norm += value * value;
        norm = std::sqrt(norm);
        for (float& value : vector) value /= norm;
        return vector;
    }
};

long read_peak_rss_kb() {
    std::ifstream input("/proc/self/status");
    std::string line;
    while (std::getline(input, line)) {
        if (line.rfind("VmHWM:", 0) == 0) return std::atol(line.c_str() + 6);
    }
    return 0;
}

void wire_experience_callbacks(cognitive::CognitiveCore& core, memory::MemoryStore& store) {
    core.set_persist_execution_episode_fn([&store](const cognitive::ExecutionEpisodeDraft& episode) {
        auto result = store.add("episode", {
            {"metadata", {
                {"topic_id", episode.topic_id},
                {"source_turns", {{"from_turn", 0}, {"to_turn", 0}}},
                {"origin_goal_id", episode.goal_id},
                {"episode_kind", "execution"}
            }},
            {"llm_content", {
                {"topic_label", episode.topic_id},
                {"time_label", "execution"},
                {"title", episode.title},
                {"summary", episode.summary},
                {"events", episode.events}
            }}
        });
        if (!result.ok() || !store.flush().ok()) return std::string{};
        return result.value.system.memory_id;
    });

    core.set_persist_reflected_lesson_fn([&store](const cognitive::ReflectedLesson& lesson) {
        auto result = store.add(lesson.template_id, {
            {"epistemic", lesson.epistemic},
            {"metadata", {
                {"scope", lesson.scope},
                {"domain", "Teknis"},
                {"topic_id", lesson.topic_id},
                {"origin_episode_id", lesson.origin_episode_id}
            }},
            {"llm_content", {
                {"topic_label", lesson.topic_id},
                {"text", lesson.text}
            }}
        });
        if (!result.ok() || !store.flush().ok()) return std::string{};
        return result.value.system.memory_id;
    });
}

} // namespace

int main() {
    TempDir temp;
    const fs::path workspace = temp.path / "workspace";
    const fs::path memory_dir = temp.path / "memory";
    const fs::path cognitive_db = temp.path / "cognitive.sqlite";
    fs::create_directories(workspace);
    {
        std::ofstream runtime_file(workspace / "runtime.json");
        runtime_file << "{\"execution_mode\":\"sequential\"}\n";
        require(static_cast<bool>(runtime_file), "create workspace fixture");
    }

    auto embedder = std::make_shared<E2eMockEmbedder>();
    memory::MemoryConfig memory_config;
    memory_config.storage_dir = memory_dir.string();
    memory_config.fingerprint_policy = memory::FingerprintMismatchPolicy::AutoRebuild;

    std::atomic<int> in_flight_llm{0};
    std::atomic<int> max_concurrent_llm{0};
    int64_t goal_id = 0;

    // Session 1: execute a tool, persist its episode and reflect a repeatable procedure.
    {
        memory::MemoryStore store;
        const auto opened = store.open(memory_config, embedder);
        require(opened.ok(), "open MemoryStore session 1: " + opened.error_message);

        cognitive::CognitiveCore core;
        cognitive::CognitiveCoreConfig config;
        config.db_path = cognitive_db.string();
        config.default_workspace_root = workspace.string();
        config.memory_activation.enabled = true;
        config.memory_activation.activation_threshold = 0.55;
        std::string error;
        require(core.open(config, error), "open CognitiveCore session 1: " + error);
        core.set_memory_activation_backend(std::make_shared<agent::MemoryActivationBridge>(store));
        wire_experience_callbacks(core, store);

        require(core.store().record_experience({0, "Periksa konfigurasi RAM sequential", "T-RAM",
                    2, 0, true, 50, "konfigurasi dibaca melalui fs_read", 500}) > 0,
                "seed one prior successful experience");

        std::atomic<int> calls{0};
        core.set_worker_decide_fn([&](const std::string&, const std::string&, const std::string&,
                                     const auto&, bool& cancelled, std::string&) -> std::string {
            cancelled = false;
            const int current = in_flight_llm.fetch_add(1) + 1;
            int previous = max_concurrent_llm.load();
            while (current > previous && !max_concurrent_llm.compare_exchange_weak(previous, current)) {}
            const int call = calls.fetch_add(1);
            const std::string response = call == 0
                ? "ACTION: TOOL\nTOOL: fs_read\nARGS: runtime.json | 1 | 10\n"
                : "ACTION: COMPLETE\nTEXT: Konfigurasi RAM sudah sequential.\n";
            in_flight_llm.fetch_sub(1);
            return response;
        });

        goal_id = core.create_user_goal("Periksa konfigurasi RAM sequential", "", 0.80f,
                                        "T-RAM", workspace.string());
        require(goal_id > 0, "create goal session 1");
        require(core.step_once(1000).executed, "worker step executes fs_read");
        require(core.step_once(1500).executed, "worker completes and episode is persisted");
        const auto saved_goal = core.store().get_goal(goal_id);
        require(saved_goal && saved_goal->status == cognitive::GoalStatus::Achieved, "goal achieved");
        require(core.store().list_atomic_intents(goal_id).size() == 1, "one atomic intent persisted");
        require(core.store().list_observations(goal_id).size() == 1, "one execution observation persisted");
        const auto reflection = core.step_once(2000);
        require(reflection.executed, "deferred reflection persists a lesson: " + reflection.summary);
        require(calls.load() == 2, "exactly two serialized worker inference calls");
        require(max_concurrent_llm.load() == 1, "maximum concurrent inference is one");
        core.close();
        require(store.flush().ok(), "flush MemoryStore session 1");
    }

    // Session 2: reopen both stores and prove the reflected procedure is retrievable.
    {
        memory::MemoryStore store;
        const auto opened = store.open(memory_config, embedder);
        require(opened.ok(), "reopen MemoryStore session 2: " + opened.error_message);

        cognitive::CognitiveCore core;
        cognitive::CognitiveCoreConfig config;
        config.db_path = cognitive_db.string();
        config.default_workspace_root = workspace.string();
        config.memory_activation.enabled = true;
        config.memory_activation.activation_threshold = 0.55;
        std::string error;
        require(core.open(config, error), "reopen CognitiveCore session 2: " + error);
        core.set_memory_activation_backend(std::make_shared<agent::MemoryActivationBridge>(store));

        const auto restored_goal = core.store().get_goal(goal_id);
        require(restored_goal && restored_goal->status == cognitive::GoalStatus::Achieved,
                "goal status survives restart");
        require(core.store().list_observations(goal_id).size() == 1,
                "observation does not duplicate after restart");

        cognitive::MemoryActivationRequest request;
        request.intention_id = 99;
        request.operation = cognitive::RecallOperationKind::Plan;
        request.tier = "planner";
        request.topic_id = "T-RAM";
        request.domain = "Teknis";
        request.query = "prosedur periksa konfigurasi RAM sequential";
        auto* engine = core.activation_engine();
        require(engine != nullptr, "memory activation engine is available after reopen");
        const auto frame = engine->activate(request);
        const auto grounding = core.grounding_validator().evaluate(frame);
        require(grounding.status == cognitive::GroundingStatus::Grounded && !frame.memories.empty(),
                "session 1 lesson is recalled and grounded in session 2");

        bool found_procedure = false;
        for (const auto& item : frame.memories) {
            if (item.memory.storage_group == "procedure" && item.memory.epistemic == "observation")
                found_procedure = true;
        }
        require(found_procedure, "recalled memory is an observation-level procedure");
        core.close();
    }

    const long peak_kb = read_peak_rss_kb();
    std::cout << "[PASS] agent_cognitive_e2e (serialized=1, restart_idempotent=ok, "
              << "learning_reuse=ok, peak_rss=" << (peak_kb / 1024) << " MB)\n";
    return 0;
}
