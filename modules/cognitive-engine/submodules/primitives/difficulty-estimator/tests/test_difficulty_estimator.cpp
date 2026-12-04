#include "cognitive/difficulty_estimator/difficulty_estimator.hpp"

#include <iostream>
#include <memory>
#include <stdexcept>

using namespace simulacrum::cognitive;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}

class InMemoryExperienceRepo final : public IExperienceRepository {
public:
    std::vector<TaskExperience> items;
    bool is_available() const override { return true; }
    int64_t record_experience(const TaskExperience& exp) override {
        TaskExperience copy = exp;
        copy.exp_id = static_cast<int64_t>(items.size() + 1);
        items.push_back(copy);
        return copy.exp_id;
    }
    std::vector<TaskExperience> find_similar_experiences(
        const std::string& query, const std::string& topic, size_t limit) const override {
        std::vector<TaskExperience> result;
        for (const auto& item : items) {
            if ((!topic.empty() && item.topic_id == topic) || query.find(item.goal_title) != std::string::npos) {
                result.push_back(item);
                if (result.size() >= limit) break;
            }
        }
        return result;
    }
};

class MockMemoryProvider final : public ExperienceMemoryProvider {
public:
    std::vector<MemoryExperienceHint> hints;
    std::vector<MemoryExperienceHint> query_experience(const std::string&, const std::string&, size_t) const override {
        return hints;
    }
};

void test_estimation() {
    InMemoryExperienceRepo repo;
    repo.record_experience({0, "Cek git status", "T-GIT", 2, 0, true, 100, "", 1});
    repo.record_experience({0, "Refactor linker", "T-BUILD", 7, 2, true, 500, "", 2});
    auto memory = std::make_shared<MockMemoryProvider>();
    DifficultyEstimatorEngine estimator(&repo, memory);

    auto easy = estimator.estimate_initial("Cek git status", "", "T-GIT");
    require(easy.difficulty == DifficultyClass::Easy && easy.ease >= 0.70f, "pengalaman mudah menghasilkan Easy");

    auto hard = estimator.estimate_initial("Refactor linker", "", "T-BUILD");
    require(hard.difficulty == DifficultyClass::Hard && hard.ease <= 0.30f, "pengalaman bercabang menghasilkan Hard");

    memory->hints.push_back({"procedure", 0.80f, false, false});
    auto boosted = estimator.estimate_initial("Tugas baru", "", "T-NOVEL");
    require(boosted.ease >= 0.65f && boosted.difficulty == DifficultyClass::Easy, "procedure hint meningkatkan ease");

    int branches = 0;
    float ease = 0.65f;
    DifficultyClass difficulty = DifficultyClass::Easy;
    estimator.escalate_branch_metrics(branches, ease, difficulty, 2, 42);
    require(branches == 2 && difficulty == DifficultyClass::Hard && ease <= 0.25f,
            "escalate_branch_metrics menurunkan ease");
}

} // namespace

int main() {
    try {
        test_estimation();
        std::cout << "[PASS] DifficultyEstimatorEngine tanpa SQLite\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "[FAIL] " << error.what() << "\n";
        return 1;
    }
}
