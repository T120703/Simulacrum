#include "graph/hcsr_graph_index.hpp"
#include "storage/main_coordinator_db.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::memory;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("memory-stage3-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_basic_edges_idempotency_and_bitmask() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir = tmp.path.string();

    MainCoordinatorDB db;
    require(db.open((tmp.path / "memory_main.sqlite").string(), cfg).ok(), "open db");

    HcsrGraphIndex graph;
    require(graph.initialize(&db, cfg).ok(), "init hcsr");

    // Self-loop ditolak
    require(!graph.add_edge(1, 1, RelationType::RelatedTo).ok(), "self-loop harus ditolak");

    auto a1 = graph.add_edge(1, 2, RelationType::Supersedes, 99, 1000);
    auto a2 = graph.add_edge(1, 3, RelationType::Contradicts, 99, 1001);
    auto a3 = graph.add_edge(1, 2, RelationType::Supersedes, 100, 1002); // duplikat -> update idempoten
    require(a1.ok() && a1.value == true, "insert 1->2");
    require(a2.ok() && a2.value == true, "insert 1->3");
    require(a3.ok() && a3.value == false, "duplikat mengembalikan false");
    require(graph.stats().total_directed_edges == 2, "total directed edges harus 2");

    // Filter bitmask hanya Contradicts
    auto contra = graph.get_neighbors(1, TraverseDirection::Outgoing, relation_bit(RelationType::Contradicts));
    require(contra.ok() && contra.value.size() == 1 && contra.value[0].neighbor_node_id == 3,
            "bitmask filter Contradicts");

    // Arah IN pada node 2 harus menemukan node 1 dengan metadata terbaru (origin_ep=100)
    auto in2 = graph.get_neighbors(2, TraverseDirection::Incoming, relation_bit(RelationType::Supersedes));
    require(in2.ok() && in2.value.size() == 1 &&
            in2.value[0].neighbor_node_id == 1 &&
            in2.value[0].origin_ep_node_id == 100,
            "incoming edge & metadata update");

    // Hapus 1 edge
    auto rm = graph.remove_edge(1, 3, RelationType::Contradicts);
    require(rm.ok() && rm.value == true, "remove edge");
    require(!graph.has_any_edge(1, TraverseDirection::Outgoing, relation_bit(RelationType::Contradicts)).value,
            "has_any_edge false pasca remove");
    require(graph.stats().total_directed_edges == 1, "sisa 1 edge");
}

void test_hub_node_auto_split_auto_merge_and_persistence() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir               = tmp.path.string();
    cfg.csr_partition_nodes       = 16;
    cfg.csr_max_chunk_edges       = 16; // kecil agar auto-split & auto-merge terpicu agresif
    cfg.csr_merge_threshold_edges = 8;

    const std::string db_path = (tmp.path / "memory_main.sqlite").string();

    {
        MainCoordinatorDB db;
        require(db.open(db_path, cfg).ok(), "open db");
        HcsrGraphIndex graph;
        require(graph.initialize(&db, cfg).ok(), "init hcsr");

        // Hub node 5 terhubung ke 100 tetangga berbeda -> wajib dipecah ke banyak chunk (tidak menumpuk 1 baris!)
        for (uint32_t dst = 10; dst < 110; ++dst) {
            auto rel = (dst % 2 == 0) ? RelationType::RelatedTo : RelationType::Supports;
            auto r = graph.add_edge(5, dst, rel, 0, static_cast<int64_t>(dst));
            require(r.ok() && r.value, "insert hub edge ke-" + std::to_string(dst));
        }

        const auto st = graph.stats();
        require(st.total_directed_edges == 100, "100 edge hub tersimpan");
        require(st.total_chunks > 10, "hub 100 edge dengan max=16 harus terpecah ke banyak chunk");

        auto all_out = graph.get_neighbors(5, TraverseDirection::Outgoing);
        require(all_out.ok() && all_out.value.size() == 100, "semua 100 tetangga hub terbaca utuh lintas chunk");

        auto only_supports = graph.get_neighbors(5, TraverseDirection::Outgoing, relation_bit(RelationType::Supports));
        require(only_supports.ok() && only_supports.value.size() == 50, "filter relasi pada hub lintas chunk");

        // Hapus 90 edge -> memicu auto-merge chunk bertetangga
        for (uint32_t dst = 20; dst < 110; ++dst) {
            auto rel = (dst % 2 == 0) ? RelationType::RelatedTo : RelationType::Supports;
            auto r = graph.remove_edge(5, dst, rel);
            require(r.ok() && r.value, "remove hub edge ke-" + std::to_string(dst));
        }

        const auto st_after = graph.stats();
        require(st_after.total_directed_edges == 10, "sisa tepat 10 edge");
        require(st_after.total_chunks < st.total_chunks, "auto-merge harus mengurangi jumlah chunk");
    }

    // Reopen dari disk untuk verifikasi persistensi biner H-CSR
    {
        MainCoordinatorDB db;
        require(db.open(db_path, cfg).ok(), "reopen db");
        HcsrGraphIndex graph;
        require(graph.initialize(&db, cfg).ok(), "re-init hcsr");

        require(graph.stats().total_directed_edges == 10, "10 edge bertahan setelah reopen");
        auto outs = graph.get_neighbors(5, TraverseDirection::Outgoing);
        require(outs.ok() && outs.value.size() == 10, "10 tetangga terbaca setelah reopen");
    }
}

void test_bfs_traversal_cycles_anchor_trace_and_remove_all() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir = tmp.path.string();

    MainCoordinatorDB db;
    require(db.open((tmp.path / "memory_main.sqlite").string(), cfg).ok(), "open db");
    HcsrGraphIndex graph;
    require(graph.initialize(&db, cfg).ok(), "init hcsr");

    // Buat graf bersiklus: 1 -> 2 -> 3 -> 1, dan 2 -> 4 (OriginEpisode)
    require(graph.add_edge(1, 2, RelationType::RelatedTo).ok(), "1->2");
    require(graph.add_edge(2, 3, RelationType::DependsOn).ok(), "2->3");
    require(graph.add_edge(3, 1, RelationType::Supports).ok(),  "3->1 (siklus)");
    require(graph.add_edge(2, 4, RelationType::OriginEpisode).ok(), "2->4");

    // BFS depth 2 dari anchor 1 (Outgoing) -> harus menemukan 2 (depth 1), 3 & 4 (depth 2) tanpa infinite loop
    auto trav = graph.traverse_nodes({1}, TraverseDirection::Outgoing, 0xFFFFu, 2, 16, false);
    require(trav.ok() && trav.value.nodes.size() == 3, "BFS depth 2 dapat tepat 3 node tanpa duplikasi siklus");
    require(trav.value.nodes[0].node_id == 2 && trav.value.nodes[0].depth == 1 &&
            trav.value.nodes[0].origin_anchor_node_id == 1,
            "node 2 pada depth 1 ber-anchor 1");

    // Hapus seluruh edge milik node 2 (simulasi hard delete memory 2)
    auto rm_all = graph.remove_all_for_node(2);
    require(rm_all.ok() && rm_all.value == 3, "remove_all_for_node(2) harus menghapus 3 edge terkait");
    require(graph.stats().total_directed_edges == 1, "hanya edge 3->1 yang tersisa");
    require(graph.get_neighbors(1, TraverseDirection::Outgoing).value.empty(), "edge 1->2 ikut bersih");
    require(graph.get_neighbors(4, TraverseDirection::Incoming).value.empty(), "edge 2->4 ikut bersih");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"H-CSR basic edges, idempotency, & bitmask",      test_basic_edges_idempotency_and_bitmask},
        {"H-CSR hub auto-split, auto-merge, & persistence", test_hub_node_auto_split_auto_merge_and_persistence},
        {"H-CSR BFS cycle guard, anchor trace, & rm_all",  test_bfs_traversal_cycles_anchor_trace_and_remove_all},
    };

    int failed = 0;
    std::cout << "=== MEMORY MODULE STAGE 3 TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try {
            fn();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
