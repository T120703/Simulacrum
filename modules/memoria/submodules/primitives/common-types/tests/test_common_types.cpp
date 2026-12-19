#include "memoria/common/core_types.hpp"
#include "memoria/common/math_utils.hpp"
#include "memoria/status.hpp"
#include "memoria/types.hpp"
#include "memoria/locked_buffer.hpp"
#include "memoria/common/path_utils.hpp"
#include "memoria/common/status.hpp"
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
using namespace simulacrum::memoria;
namespace {
void require(bool ok, const char* msg) { if (!ok) throw std::runtime_error(msg); }
void test_status_result() {
    auto a = Result<int>::success(42); require(a && a.value == 42, "Result success");
    auto b = Result<int>::error(MemoriaStatus::ErrorWriteGuardViolation, "blocked");
    require(!b && std::string(memoria_status_name(b.status)) == "error_write_guard_violation", "Result error");
    require(Result<void>::success().ok(), "void success");
}
void test_enums_and_guards() {
    ResidencyTier r{}; require(parse_residency("pinned_ram", r) && r == ResidencyTier::PinnedRam, "residency parse");
    ActivationMode a{}; require(parse_activation_mode("manual", a) && a == ActivationMode::Manual, "activation parse");
    PolicyEffect e{}; require(parse_policy_effect("block", e) && e == PolicyEffect::Block, "effect parse");
    WriteGuard g{}; require(parse_write_guard("locked", g) && can_mutate_with_guard(g, MutationOrigin::System), "write guard");
    require(!can_mutate_with_guard(WriteGuard::Protected, MutationOrigin::Agent), "protected blocks agent");
    EmbeddingTask t{}; require(parse_embedding_task("code_retrieval", t) && t == EmbeddingTask::CodeRetrieval, "task parse");
    EpistemicLevel ep{}; require(parse_epistemic("user_fact", ep) && !can_supersede_epistemic(EpistemicLevel::Hypothesis, ep), "epistemic guard");
    RelationType rel{}; require(parse_relation("contradicts", rel) && (relation_bit(rel) & relations_to_mask({rel})), "relation mask");
    TraverseDirection d{}; require(parse_direction("incoming", d) && d == TraverseDirection::Incoming, "direction parse");
}
void test_json_projection() {
    MemoryRecord r; r.system.memory_id = "P-000001"; r.system.sector_id = "persona";
    r.system.residency = ResidencyTier::PinnedRam; r.system.epistemic = EpistemicLevel::UserFact;
    r.metadata = {{"priority", 100}}; r.llm_content = {{"name", "Simulacrum"}};
    const Json j = r.to_json(); require(j["system"]["residency"] == "pinned_ram" && j["system"]["epistemic"] == "user_fact", "record JSON");
    ChangeEvent ev; ev.kind = EventKind::Superseded; ev.store_revision = 12;
    require(ev.to_json()["kind"] == "superseded" && ev.to_json()["store_revision"] == 12, "event JSON");
    require(r.llm_view()["name"] == "Simulacrum", "LLM view");
}
void test_math_mrl() {
    const size_t max = std::numeric_limits<size_t>::max();
    require(sat_add(max, 1) == max && sat_mul(max, 2) == max && sat_mul(0, max) == 0, "saturating math");
    int32_t n = 0; require(parse_non_negative_int32("768", n) && n == 768, "parse integer");
    require(!parse_non_negative_int32("-1", n) && !parse_non_negative_int32("2x", n), "reject invalid integers");
    const auto v = mrl_truncate_and_normalize({3, 4, 5}, 2);
    require(v.size() == 2 && std::fabs(v[0] - .6f) < 1e-5f && std::fabs(v[1] - .8f) < 1e-5f, "MRL truncate normalize");
    require(mrl_truncate_and_normalize({1, 2}, 3).empty(), "reject oversized MRL");
}
void test_path_utils() {
    std::string out, err; require(!normalize_absolute_file_path("relative/file", out, err), "reject relative path");
    require(!normalize_absolute_file_path("/tmp/folder/", out, err), "reject directory path");
    require(normalize_absolute_file_path("/tmp/a/../b.sqlite", out, err) && out.find("..") == std::string::npos, "normalize absolute path");
    require(sanitize_sector_name("my/sector:1") == "my_sector_1" && sanitize_sector_name("") == "general", "sanitize sector");
}
}
int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"status and Result", test_status_result}, {"enum roundtrips and guards", test_enums_and_guards},
        {"JSON projections", test_json_projection}, {"math and MRL", test_math_mrl}, {"path utilities", test_path_utils}};
    int failed = 0; for (const auto& t : tests) { try { t.second(); std::cout << "[PASS] " << t.first << '\n'; }
        catch (const std::exception& e) { ++failed; std::cerr << "[FAIL] " << t.first << ": " << e.what() << '\n'; } }
    std::cout << tests.size() - failed << " PASS, " << failed << " FAIL\n";
    return failed ? 1 : 0;
}
