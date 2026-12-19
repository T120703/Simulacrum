#include "test_helpers.hpp"

namespace {

void test_precisions_and_metrics(const std::filesystem::path& dir) {
    std::cout << "[2/10] Presisi Float32, Float16, Int8 & metrik jarak...\n";
    const std::vector<VectorPrecision> precisions = {
        VectorPrecision::Float32, VectorPrecision::Float16, VectorPrecision::Int8
    };

    for (size_t i = 0; i < precisions.size(); ++i) {
        StoreConfig cfg;
        cfg.db_path = (dir / ("prec_" + std::to_string(i) + ".sqlite")).string();
        cfg.dimension = 4;
        cfg.precision = precisions[i];
        cfg.metric = DistanceMetric::Cosine;

        RagStore s;
        require(s.open(cfg).ok(), "open precision gagal");

        s.upsert({"a", {0.9f, 0.1f, 0.0f, 0.0f}, "dekat", {}});
        s.upsert({"b", {0.0f, 0.0f, 1.0f, 0.0f}, "jauh", {}});

        SearchRequest q;
        q.query_vector = {1.0f, 0.0f, 0.0f, 0.0f};
        q.top_k = 2;
        auto res = s.search(q, true);
        require(res.ok() && res.value.hits.size() == 2, "search gagal");
        require(res.value.hits[0].id == "a", "urutan ranking salah");
        require(res.value.hits[0].score > 0.95f, "cosine similarity meleset jauh");
    }
}

} // namespace
