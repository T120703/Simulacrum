#pragma once

#include "memory/embedding_adapter.hpp"
#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"
#include "memory/template_registry.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::memory {

// =============================================================================
// MEMORY STORE — FACADE PUBLIK UTAMA (Thread-Safe, PIMPL, Output Format Penuh)
//
// Fitur Utama : add, overwrite, supersede, archive, remove, get, locate, search
// Fitur Lanjut:
//   1. Storage berbasis folder path + multi-DB per kelompok jenis (shards/)
//   2. Pemisahan metadata & indeks pencarian (search_index/ via RagStoreManager)
//   3. Keamanan fingerprint embedding terpusat (<storage_dir>/embedding_fingerprint.json)
//   4. Graf asosiasi 2-Level Hierarchical CSR di DB utama (memory_main.sqlite)
//   5. Sistem Template JSON Hierarkis (Atomic Memory & Episode)
//   6. Pencarian lanjutan terbatas asosiasi Anchor ID (AnchorScope)
// =============================================================================
class MemoryStore {
public:
    MemoryStore();
    ~MemoryStore();

    MemoryStore(const MemoryStore&) = delete;
    MemoryStore& operator=(const MemoryStore&) = delete;

    // Lifecycle (berbasis folder path di MemoryConfig::storage_dir)
    Result<void> open(const MemoryConfig& config, MemoryEmbeddingAdapter::Ptr embedder);
    Result<void> open(const std::string& config_json_path, MemoryEmbeddingAdapter::Ptr embedder);
    Result<void> flush();
    void         close();
    bool         is_open() const;
    bool         is_read_only() const;

    // -------------------------------------------------------------------------
    // 1. MENYIMPAN (Atomic Memory, Episode, atau template custom lainnya)
    //    Payload input: {"metadata": {...}, "llm_content": {...}, "epistemic": "..."}
    //    Mengembalikan MemoryRecord format penuh (3 zona: system, metadata, llm_content).
    // -------------------------------------------------------------------------
    Result<MemoryRecord> add(const std::string& template_id, const Json& input_payload);
    Result<MemoryRecord> add(const std::string& template_id,
                             const Json& input_payload,
                             const std::vector<float>& embedding);

    // -------------------------------------------------------------------------
    // 2. MENIMPA
    //    - overwrite: menimpa in-place pada memory_id yang sama (bisa ganti template/shard)
    //    - supersede: menimpa berantai LAM v2 (buat record baru, depth+1 rantai lama,
    //                 auto-archive bila > N, proteksi epistemik, edge 'supersedes')
    // -------------------------------------------------------------------------
    Result<MemoryRecord> overwrite(const std::string& memory_id,
                                   const Json& updated_payload,
                                   const std::string& new_template_id = "");
    Result<MemoryRecord> overwrite(const std::string& memory_id,
                                   const Json& updated_payload,
                                   const std::vector<float>& embedding,
                                   const std::string& new_template_id = "");

    Result<SupersedeResult> supersede(const std::string& old_memory_id,
                                      const Json& replacement_payload,
                                      const std::string& new_template_id = "");
    Result<SupersedeResult> supersede(const std::string& old_memory_id,
                                      const Json& replacement_payload,
                                      const std::vector<float>& embedding,
                                      const std::string& new_template_id = "");

    // -------------------------------------------------------------------------
    // 3. MENGHAPUS
    //    - archive: soft-delete (status -> archived/archived_cold, cabut dr search_index)
    //    - remove : hard-delete (hapus permanen dr shard, locator, search_index, & graf H-CSR)
    // -------------------------------------------------------------------------
    Result<DeleteResult> archive(const std::string& memory_id);
    Result<DeleteResult> remove(const std::string& memory_id);

    // -------------------------------------------------------------------------
    // 4. MENCARI (Normal & Anchor-Scoped) — Output Format Penuh
    // -------------------------------------------------------------------------
    Result<MemoryRecord>       get(const std::string& memory_id) const;
    Result<MemoryLocation>     locate(const std::string& memory_id) const;

    Result<MemorySearchResult> search(const std::string& query_text,
                                      const MemorySearchQuery& query = {}) const;
    Result<MemorySearchResult> search(const std::vector<float>& query_vector,
                                      const MemorySearchQuery& query = {}) const;

    // Pencarian murni berbasis asosiasi Anchor ID + filter metadata (tanpa query teks/vektor)
    Result<MemorySearchResult> search_by_anchor(const MemorySearchQuery& query) const;

    // -------------------------------------------------------------------------
    // 5. GRAF ASOSIASI (2-Level Hierarchical CSR) — Output Format Penuh
    // -------------------------------------------------------------------------
    Result<MemoryLink>          link(const std::string& source_id,
                                     const std::string& target_id,
                                     RelationType relation,
                                     const std::string& origin_episode_id = "");
    Result<bool>                unlink(const std::string& source_id,
                                       const std::string& target_id,
                                       RelationType relation);

    Result<GraphTraverseResult> traverse(const std::vector<std::string>& start_ids,
                                         const GraphQuery& query = {}) const;

    Result<GraphTraverseResult> get_supersede_chain(const std::string& memory_id,
                                                    int max_depth = 5) const;
    Result<GraphTraverseResult> get_conflicts(const std::string& memory_id) const;

    // -------------------------------------------------------------------------
    // 6. TEMPLATE, RENDER OPSIONAL, & MAINTENANCE
    // -------------------------------------------------------------------------
    const TemplateRegistry& templates() const;
    std::string             render_record(const MemoryRecord& record) const;
    std::string             render_records(const std::vector<MemoryRecord>& records,
                                           const std::string& separator = "\n") const;

    Result<void>            rebuild_search_index();
    MemoryStats             stats() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::memory
