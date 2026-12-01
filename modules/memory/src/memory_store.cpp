#include "memory/memory_store.hpp"

#include "graph/hcsr_graph_index.hpp"
#include "memory/fingerprint_guard.hpp"
#include "storage/main_coordinator_db.hpp"
#include "storage/search_index_manager.hpp"
#include "storage/shard_store_manager.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>

namespace simulacrum::memory {

namespace fs = std::filesystem;

namespace {

int64_t now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool valid_embedding(const std::vector<float>& vec, int32_t expected_dim) {
    if (vec.empty()) return false;
    if (expected_dim > 0 && static_cast<int32_t>(vec.size()) != expected_dim) return false;
    for (float x : vec) {
        if (!std::isfinite(x)) return false;
    }
    return true;
}

bool record_matches_filters(const TemplateRegistry& reg,
                            const MemoryRecord& rec,
                            const std::vector<std::string>& template_ids,
                            const std::vector<MetadataCondition>& filters) {
    if (!template_ids.empty()) {
        if (std::find(template_ids.begin(), template_ids.end(), rec.system.template_id) ==
            template_ids.end()) {
            return false;
        }
    }
    if (filters.empty()) return true;

    const auto smeta = reg.extract_search_metadata(rec.system.template_id, rec);
    for (const auto& c : filters) {
        auto it = smeta.find(c.key);
        if (c.op == MetadataCondition::Op::Equals) {
            if (c.values.empty() || it == smeta.end() || it->second != c.values[0]) return false;
        } else if (c.op == MetadataCondition::Op::NotEquals) {
            if (!c.values.empty() && it != smeta.end() && it->second == c.values[0]) return false;
        } else if (c.op == MetadataCondition::Op::In) {
            if (it == smeta.end()) return false;
            if (std::find(c.values.begin(), c.values.end(), it->second) == c.values.end()) return false;
        }
    }
    return true;
}

} // namespace

class MemoryStore::Impl {
public:
    ~Impl() { close(); }

    Result<void> open(const MemoryConfig& config, MemoryEmbeddingAdapter::Ptr embedder) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        close_locked();

        if (config.storage_dir.empty()) {
            return Result<void>::error(MemoryStatus::ErrorInvalidConfig,
                                       "MemoryConfig::storage_dir wajib diisi");
        }

        std::error_code ec;
        const fs::path abs_dir = fs::absolute(fs::path(config.storage_dir), ec);
        if (ec) {
            return Result<void>::error(MemoryStatus::ErrorInvalidConfig,
                                       "storage_dir tidak valid: " + ec.message());
        }
        fs::create_directories(abs_dir, ec);
        if (ec) {
            return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                       "Gagal membuat folder storage_dir: " + ec.message());
        }

        cfg_             = config;
        cfg_.storage_dir = abs_dir.string();
        embedder_        = std::move(embedder);
        read_only_mode_  = false;
        index_generation_ = 1;

        // 1. Muat & kompilasi Hierarchical Template Registry
        templates_.clear();
        if (cfg_.template_paths.empty()) {
            if (auto r = templates_.load_builtin_lam_v2(); !r) return r;
        } else {
            for (const auto& p : cfg_.template_paths) {
                Result<void> lr;
                if (fs::is_directory(p, ec)) lr = templates_.add_definitions_from_directory(p);
                else                         lr = templates_.add_definitions_from_file(p);
                if (!lr) return lr;
            }
            if (auto r = templates_.compile(); !r) return r;
        }

        // 2. Buka DB Utama (memory_main.sqlite) + Graf H-CSR + Shard Manager
        const std::string main_db_path = (abs_dir / "memory_main.sqlite").string();
        if (auto r = coord_db_.open(main_db_path, cfg_); !r) {
            close_locked();
            return r;
        }
        if (auto r = graph_.initialize(&coord_db_, cfg_); !r) {
            close_locked();
            return r;
        }
        if (auto r = shards_.open((abs_dir / "shards").string(), cfg_); !r) {
            close_locked();
            return r;
        }

        // 3. Verifikasi Keamanan Fingerprint Embedding Terpusat di Level Folder
        const bool has_ready_embedder = (embedder_ != nullptr && embedder_->ready());
        if (!has_ready_embedder) {
            if (cfg_.fingerprint_policy == FingerprintMismatchPolicy::ReadOnlyNoSearch) {
                read_only_mode_ = true;
                open_           = true;
                return Result<void>::success();
            }
            close_locked();
            return Result<void>::error(MemoryStatus::ErrorEmbeddingNotReady,
                                       "Embedding adapter null atau belum ready()");
        }

        FingerprintGuard guard(cfg_.storage_dir);
        const auto searchable_groups = templates_.searchable_storage_groups();
        const auto expected = FingerprintGuard::build_expected(
            embedder_->identity(), cfg_, searchable_groups, 1, "ready");
        const auto chk = guard.verify(expected);

        const std::string search_dir = guard.search_index_dir();
        if (chk.state == FingerprintCheckState::FreshDirectory) {
            if (auto r = search_index_.open(search_dir, cfg_, embedder_->dimension()); !r) {
                close_locked();
                return r;
            }
            if (auto r = guard.write_atomic(expected); !r) {
                close_locked();
                return r;
            }
            index_generation_ = 1;
        } else if (chk.state == FingerprintCheckState::Matched) {
            if (auto r = search_index_.open(search_dir, cfg_, embedder_->dimension()); !r) {
                close_locked();
                return r;
            }
            index_generation_ = chk.existing.index_generation;
        } else {
            // Mismatch / InterruptedRebuild / MissingOrCorrupted
            if (cfg_.fingerprint_policy == FingerprintMismatchPolicy::Reject) {
                close_locked();
                const MemoryStatus st = (chk.state == FingerprintCheckState::Mismatch)
                                            ? MemoryStatus::ErrorEmbeddingMismatch
                                            : MemoryStatus::ErrorIndexCorrupted;
                return Result<void>::error(st, chk.detail);
            }
            if (cfg_.fingerprint_policy == FingerprintMismatchPolicy::ReadOnlyNoSearch) {
                read_only_mode_   = true;
                index_generation_ = chk.existing.index_generation;
                open_             = true;
                return Result<void>::success();
            }
            // AutoRebuild
            if (auto r = search_index_.open(search_dir, cfg_, embedder_->dimension()); !r) {
                close_locked();
                return r;
            }
            const uint64_t next_gen = std::max<uint64_t>(1, chk.existing.index_generation) + 1;
            if (auto r = rebuild_search_index_locked(next_gen); !r) {
                close_locked();
                return r;
            }
        }

        open_ = true;
        return Result<void>::success();
    }

    Result<void> flush() {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (search_index_.is_open()) {
            return search_index_.flush_all();
        }
        return Result<void>::success();
    }

    void close() {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        close_locked();
    }

    bool is_open() const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        return open_;
    }

    bool is_read_only() const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        return read_only_mode_;
    }

    // =========================================================================
    // 1. ADD
    // =========================================================================
    Result<MemoryRecord> add(const std::string& template_id,
                             const Json& input_payload,
                             const std::vector<float>* precomputed_vec) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemoryRecord>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<MemoryRecord>::error(MemoryStatus::ErrorReadOnly,
                                               "MemoryStore dalam mode read-only (jalankan rebuild_search_index)");
        }
        return add_locked(template_id, input_payload, precomputed_vec);
    }

    // =========================================================================
    // 2. OVERWRITE (in-place)
    // =========================================================================
    Result<MemoryRecord> overwrite(const std::string& memory_id,
                                   const Json& updated_payload,
                                   const std::string& new_template_id,
                                   const std::vector<float>* precomputed_vec) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemoryRecord>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<MemoryRecord>::error(MemoryStatus::ErrorReadOnly, "MemoryStore dalam mode read-only");
        }

        auto loc_res = coord_db_.find_location(memory_id);
        if (!loc_res) return Result<MemoryRecord>::error(loc_res.status, loc_res.error_message);
        const auto old_loc = loc_res.value;

        auto old_rec_res = shards_.get_record(old_loc.storage_group, memory_id);
        if (!old_rec_res) return Result<MemoryRecord>::error(old_rec_res.status, old_rec_res.error_message);
        const auto old_rec = old_rec_res.value;

        const std::string target_tpl_id = new_template_id.empty() ? old_loc.template_id : new_template_id;
        auto mat = templates_.materialize_and_validate(target_tpl_id, updated_payload);
        if (!mat) return Result<MemoryRecord>::error(mat.status, mat.error_message);
        const auto* tpl = templates_.find(target_tpl_id);

        const int64_t now = now_epoch_ms();
        MemoryRecord rec;
        rec.system                    = old_rec.system;
        rec.system.template_id        = target_tpl_id;
        rec.system.storage_group      = tpl->policy.storage_group;
        rec.system.layer              = tpl->policy.layer;
        rec.system.epistemic          = mat.value.resolved_epistemic;
        rec.system.updated_at         = now;
        rec.system.last_reinforced_at = now;
        rec.metadata                  = std::move(mat.value.metadata);
        rec.llm_content               = std::move(mat.value.llm_content);

        // Jika status lama tidak valid untuk template baru, sesuaikan ke default_status
        if (std::find(tpl->policy.allowed_statuses.begin(), tpl->policy.allowed_statuses.end(),
                      rec.system.lifecycle_status) == tpl->policy.allowed_statuses.end()) {
            rec.system.lifecycle_status = tpl->policy.default_status;
        }

        // Hitung / validasi vektor jika record aktif & searchable
        std::vector<float> vec;
        const bool should_index = tpl->policy.searchable && (rec.system.lifecycle_status == "active");
        if (should_index) {
            auto vr = resolve_embedding_locked(target_tpl_id, rec, precomputed_vec);
            if (!vr) return Result<MemoryRecord>::error(vr.status, vr.error_message);
            vec = std::move(vr.value);
        }

        // Tulis ke shard (atau pindahkan bila storage_group berubah)
        if (auto r = shards_.move_record(old_loc.storage_group, rec.system.storage_group, rec); !r) {
            return Result<MemoryRecord>::error(r.status, r.error_message);
        }

        MemoryLocation new_loc = make_location(rec, tpl->policy.searchable);
        if (auto r = coord_db_.upsert_location(new_loc); !r) {
            return Result<MemoryRecord>::error(r.status, r.error_message);
        }

        // Sinkronisasi indeks pencarian terpisah
        if (old_loc.searchable && (old_loc.storage_group != rec.system.storage_group || !should_index)) {
            (void)search_index_.remove_entry(old_loc.storage_group, memory_id);
        }
        if (should_index) {
            const auto smeta = templates_.extract_search_metadata(target_tpl_id, rec);
            if (auto r = search_index_.upsert_active(rec.system.storage_group, memory_id, vec, smeta); !r) {
                return Result<MemoryRecord>::error(r.status, r.error_message);
            }
        }

        // Pastikan tautan struktural baru juga tercatat di graf H-CSR
        sync_structural_links_locked(rec);

        return Result<MemoryRecord>::success(std::move(rec));
    }

    // =========================================================================
    // 3. SUPERSEDE (Timpa berantai LAM v2 + proteksi epistemik + depth N)
    // =========================================================================
    Result<SupersedeResult> supersede(const std::string& old_memory_id,
                                      const Json& replacement_payload,
                                      const std::string& new_template_id,
                                      const std::vector<float>* precomputed_vec) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<SupersedeResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<SupersedeResult>::error(MemoryStatus::ErrorReadOnly, "MemoryStore dalam mode read-only");
        }

        auto old_loc_res = coord_db_.find_location(old_memory_id);
        if (!old_loc_res) return Result<SupersedeResult>::error(old_loc_res.status, old_loc_res.error_message);
        const auto old_loc = old_loc_res.value;

        auto old_rec_res = shards_.get_record(old_loc.storage_group, old_memory_id);
        if (!old_rec_res) return Result<SupersedeResult>::error(old_rec_res.status, old_rec_res.error_message);

        const std::string target_tpl_id = new_template_id.empty() ? old_loc.template_id : new_template_id;
        auto mat = templates_.materialize_and_validate(target_tpl_id, replacement_payload);
        if (!mat) return Result<SupersedeResult>::error(mat.status, mat.error_message);

        // Gerbang Proteksi Epistemik LAM v2 Bab 4
        if (cfg_.enforce_epistemic_guard &&
            !can_supersede_epistemic(mat.value.resolved_epistemic, old_rec_res.value.system.epistemic)) {
            return Result<SupersedeResult>::error(
                MemoryStatus::ErrorEpistemicViolation,
                "Proteksi epistemik: '" + std::string(epistemic_name(mat.value.resolved_epistemic)) +
                "' dilarang meng-supersede '" + epistemic_name(old_rec_res.value.system.epistemic) + "'");
        }

        // 1. Buat memori baru
        auto new_rec_res = add_locked(target_tpl_id, replacement_payload, precomputed_vec);
        if (!new_rec_res) return Result<SupersedeResult>::error(new_rec_res.status, new_rec_res.error_message);

        const int64_t now = now_epoch_ms();
        MemoryRecord new_rec = std::move(new_rec_res.value);

        // 2. Tambah edge new -> old (Supersedes) di H-CSR
        uint32_t origin_ep_node = 0;
        std::string origin_ep_id;
        if (new_rec.metadata.contains("origin_episode_id") && new_rec.metadata["origin_episode_id"].is_string()) {
            origin_ep_id = new_rec.metadata["origin_episode_id"].get<std::string>();
            if (!origin_ep_id.empty()) {
                if (auto ep_loc = coord_db_.find_location(origin_ep_id); ep_loc) {
                    origin_ep_node = ep_loc.value.node_id;
                }
            }
        }
        if (auto er = graph_.add_edge(new_rec.system.node_id, old_loc.node_id,
                                      RelationType::Supersedes, origin_ep_node, now); !er) {
            return Result<SupersedeResult>::error(er.status, er.error_message);
        }

        // 3. Kaskade supersede_depth + 1 pada old_memory_id & seluruh leluhur rantai Supersedes
        std::vector<uint32_t> chain_nodes = {old_loc.node_id};
        auto anc = graph_.traverse_nodes({old_loc.node_id}, TraverseDirection::Outgoing,
                                         relation_bit(RelationType::Supersedes), 64, 128, false);
        if (anc) {
            for (const auto& nv : anc.value.nodes) chain_nodes.push_back(nv.node_id);
        }

        std::vector<std::string> auto_archived_ids;
        std::unordered_set<uint32_t> episodes_to_check;
        MemoryRecord updated_old_rec = old_rec_res.value;

        for (uint32_t nid : chain_nodes) {
            auto nloc_res = coord_db_.find_location_by_node_id(nid);
            if (!nloc_res) continue;
            auto nloc = nloc_res.value;
            auto nrec_res = shards_.get_record(nloc.storage_group, nloc.memory_id);
            if (!nrec_res) continue;
            auto nrec = nrec_res.value;

            const int32_t next_depth = nrec.system.supersede_depth + 1;
            std::string next_status = (next_depth > cfg_.supersede_archive_depth)
                                          ? "archived"
                                          : "superseded";
            if (nrec.system.lifecycle_status == "archived" || nrec.system.lifecycle_status == "archived_cold") {
                next_status = nrec.system.lifecycle_status;
            }

            const bool became_archived = (next_status == "archived" &&
                                          nrec.system.lifecycle_status != "archived");
            if (became_archived) auto_archived_ids.push_back(nrec.system.memory_id);

            nrec.system.supersede_depth  = next_depth;
            nrec.system.lifecycle_status = next_status;
            nrec.system.updated_at       = now;

            (void)coord_db_.update_status(nrec.system.memory_id, next_status, next_depth, now);
            (void)shards_.update_system_fields(nrec.system.storage_group, nrec.system);
            if (nloc.searchable) {
                (void)search_index_.remove_entry(nloc.storage_group, nrec.system.memory_id);
            }

            collect_referenced_episodes_locked(nid, episodes_to_check);
            if (nid == old_loc.node_id) updated_old_rec = nrec;
        }

        // 4. Cek retensi Episode yatim (tidak ada lagi Atomic aktif yang merujuknya)
        auto archived_eps = archive_orphan_episodes_locked(episodes_to_check, now);

        SupersedeResult out;
        out.new_record           = std::move(new_rec);
        out.superseded_record    = std::move(updated_old_rec);
        out.created_edge         = {out.new_record.system.memory_id, old_memory_id,
                                    RelationType::Supersedes, origin_ep_id, now};
        out.auto_archived_ids    = std::move(auto_archived_ids);
        out.archived_episode_ids = std::move(archived_eps);
        return Result<SupersedeResult>::success(std::move(out));
    }

    // =========================================================================
    // 4. ARCHIVE & REMOVE
    // =========================================================================
    Result<DeleteResult> archive(const std::string& memory_id) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<DeleteResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<DeleteResult>::error(MemoryStatus::ErrorReadOnly, "MemoryStore dalam mode read-only");
        }

        auto loc_res = coord_db_.find_location(memory_id);
        if (!loc_res) return Result<DeleteResult>::error(loc_res.status, loc_res.error_message);
        const auto loc = loc_res.value;

        auto rec_res = shards_.get_record(loc.storage_group, memory_id);
        if (!rec_res) return Result<DeleteResult>::error(rec_res.status, rec_res.error_message);
        auto rec = rec_res.value;

        const int64_t now = now_epoch_ms();
        const std::string prev_status = rec.system.lifecycle_status;
        const std::string arch_status = (loc.layer == MemoryLayer::Deep) ? "archived_cold" : "archived";

        rec.system.lifecycle_status = arch_status;
        rec.system.updated_at       = now;

        if (auto r = coord_db_.update_status(memory_id, arch_status, rec.system.supersede_depth, now); !r) {
            return Result<DeleteResult>::error(r.status, r.error_message);
        }
        if (auto r = shards_.update_system_fields(loc.storage_group, rec.system); !r) {
            return Result<DeleteResult>::error(r.status, r.error_message);
        }
        if (loc.searchable) {
            (void)search_index_.remove_entry(loc.storage_group, memory_id);
        }

        std::unordered_set<uint32_t> eps;
        collect_referenced_episodes_locked(loc.node_id, eps);
        auto archived_eps = archive_orphan_episodes_locked(eps, now);

        DeleteResult out;
        out.memory_id            = memory_id;
        out.storage_group        = loc.storage_group;
        out.previous_status      = prev_status;
        out.new_status           = arch_status;
        out.removed_edges_count  = 0;
        out.archived_episode_ids = std::move(archived_eps);
        return Result<DeleteResult>::success(std::move(out));
    }

    Result<DeleteResult> remove(const std::string& memory_id) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<DeleteResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<DeleteResult>::error(MemoryStatus::ErrorReadOnly, "MemoryStore dalam mode read-only");
        }

        auto loc_res = coord_db_.find_location(memory_id);
        if (!loc_res) return Result<DeleteResult>::error(loc_res.status, loc_res.error_message);
        const auto loc = loc_res.value;

        const int64_t now = now_epoch_ms();

        // Kumpulkan peer konflik & episode asal sebelum seluruh edge dihapus
        std::unordered_set<uint32_t> conflict_peers;
        if (auto cn = graph_.get_neighbors(loc.node_id, TraverseDirection::Both,
                                           relation_bit(RelationType::Contradicts)); cn) {
            for (const auto& nb : cn.value) conflict_peers.insert(nb.neighbor_node_id);
        }
        std::unordered_set<uint32_t> eps;
        collect_referenced_episodes_locked(loc.node_id, eps);

        auto rm_edges = graph_.remove_all_for_node(loc.node_id);
        if (!rm_edges) return Result<DeleteResult>::error(rm_edges.status, rm_edges.error_message);

        if (loc.searchable) {
            (void)search_index_.remove_entry(loc.storage_group, memory_id);
        }
        (void)shards_.remove_record(loc.storage_group, memory_id);
        (void)coord_db_.remove_location(memory_id);

        // Perbarui flag has_conflict pada lawan konflik yang tersisa
        for (uint32_t peer_nid : conflict_peers) {
            refresh_conflict_flag_locked(peer_nid, now);
        }

        auto archived_eps = archive_orphan_episodes_locked(eps, now);

        DeleteResult out;
        out.memory_id            = memory_id;
        out.storage_group        = loc.storage_group;
        out.previous_status      = loc.lifecycle_status;
        out.new_status           = "deleted";
        out.removed_edges_count  = rm_edges.value;
        out.archived_episode_ids = std::move(archived_eps);
        return Result<DeleteResult>::success(std::move(out));
    }

    // =========================================================================
    // 5. GET, LOCATE, SEARCH (NORMAL & ANCHOR-SCOPED)
    // =========================================================================
    Result<MemoryRecord> get(const std::string& memory_id) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemoryRecord>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");

        auto loc_res = coord_db_.find_location(memory_id);
        if (!loc_res) return Result<MemoryRecord>::error(loc_res.status, loc_res.error_message);

        auto rec_res = shards_.get_record(loc_res.value.storage_group, memory_id);
        if (!rec_res) return rec_res;
        templates_.apply_missing_defaults(rec_res.value.system.template_id, rec_res.value);
        return rec_res;
    }

    Result<MemoryLocation> locate(const std::string& memory_id) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemoryLocation>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        return coord_db_.find_location(memory_id);
    }

    Result<MemorySearchResult> search_text(const std::string& query_text,
                                           const MemorySearchQuery& query) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemorySearchResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");

        if (query_text.empty()) {
            if (query.anchor_scope.active()) {
                return search_anchor_locked(nullptr, query);
            }
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorValidationFailed,
                                                     "query_text tidak boleh kosong tanpa AnchorScope");
        }
        if (read_only_mode_ || !search_index_.is_open()) {
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorReadOnly,
                                                     "Indeks pencarian tidak aktif (read-only mode)");
        }
        if (!embedder_ || !embedder_->ready()) {
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorEmbeddingNotReady,
                                                     "Embedding adapter belum siap");
        }
        auto vec = embedder_->embed(query_text);
        if (!valid_embedding(vec, embedder_->dimension())) {
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorEmbeddingFailed,
                                                     "Gagal menghitung embedding untuk query_text");
        }
        return search_vector_locked(vec, query);
    }

    Result<MemorySearchResult> search_vector(const std::vector<float>& query_vector,
                                             const MemorySearchQuery& query) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemorySearchResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_ || !search_index_.is_open()) {
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorReadOnly,
                                                     "Indeks pencarian tidak aktif (read-only mode)");
        }
        const int32_t expected_dim = embedder_ ? embedder_->dimension() : 0;
        if (!valid_embedding(query_vector, expected_dim)) {
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorValidationFailed,
                                                     "query_vector kosong, non-finite, atau dimensi tidak cocok");
        }
        return search_vector_locked(query_vector, query);
    }

    Result<MemorySearchResult> search_by_anchor(const MemorySearchQuery& query) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemorySearchResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (!query.anchor_scope.active()) {
            return Result<MemorySearchResult>::error(MemoryStatus::ErrorValidationFailed,
                                                     "search_by_anchor membutuhkan anchor_scope.anchor_ids non-empty");
        }
        return search_anchor_locked(nullptr, query);
    }

    // =========================================================================
    // 6. GRAF ASOSIASI PUBLIK
    // =========================================================================
    Result<MemoryLink> link(const std::string& source_id,
                            const std::string& target_id,
                            RelationType relation,
                            const std::string& origin_episode_id) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<MemoryLink>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<MemoryLink>::error(MemoryStatus::ErrorReadOnly, "MemoryStore dalam mode read-only");
        }

        auto sloc = coord_db_.find_location(source_id);
        if (!sloc) return Result<MemoryLink>::error(sloc.status, "Source tidak ditemukan: " + source_id);
        auto tloc = coord_db_.find_location(target_id);
        if (!tloc) return Result<MemoryLink>::error(tloc.status, "Target tidak ditemukan: " + target_id);

        uint32_t ep_node = 0;
        if (!origin_episode_id.empty()) {
            auto eloc = coord_db_.find_location(origin_episode_id);
            if (!eloc) {
                return Result<MemoryLink>::error(eloc.status,
                                                 "origin_episode_id tidak ditemukan: " + origin_episode_id);
            }
            ep_node = eloc.value.node_id;
        }

        const int64_t now = now_epoch_ms();
        auto ar = graph_.add_edge(sloc.value.node_id, tloc.value.node_id, relation, ep_node, now);
        if (!ar) return Result<MemoryLink>::error(ar.status, ar.error_message);

        if (relation == RelationType::Contradicts) {
            refresh_conflict_flag_locked(sloc.value.node_id, now);
            refresh_conflict_flag_locked(tloc.value.node_id, now);
        }

        return Result<MemoryLink>::success({source_id, target_id, relation, origin_episode_id, now});
    }

    Result<bool> unlink(const std::string& source_id,
                        const std::string& target_id,
                        RelationType relation) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<bool>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (read_only_mode_) {
            return Result<bool>::error(MemoryStatus::ErrorReadOnly, "MemoryStore dalam mode read-only");
        }

        auto sloc = coord_db_.find_location(source_id);
        if (!sloc) return Result<bool>::error(sloc.status, sloc.error_message);
        auto tloc = coord_db_.find_location(target_id);
        if (!tloc) return Result<bool>::error(tloc.status, tloc.error_message);

        auto rr = graph_.remove_edge(sloc.value.node_id, tloc.value.node_id, relation);
        if (!rr) return rr;

        if (rr.value && relation == RelationType::Contradicts) {
            const int64_t now = now_epoch_ms();
            refresh_conflict_flag_locked(sloc.value.node_id, now);
            refresh_conflict_flag_locked(tloc.value.node_id, now);
        }
        return rr;
    }

    Result<GraphTraverseResult> traverse(const std::vector<std::string>& start_ids,
                                         const GraphQuery& query) const {
        const auto t0 = std::chrono::steady_clock::now();
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<GraphTraverseResult>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");

        std::vector<uint32_t> start_nodes;
        std::unordered_map<uint32_t, std::string> node_to_memid;
        for (const auto& sid : start_ids) {
            auto loc = coord_db_.find_location(sid);
            if (loc) {
                start_nodes.push_back(loc.value.node_id);
                node_to_memid[loc.value.node_id] = loc.value.memory_id;
            }
        }

        GraphTraverseResult out;
        out.start_ids = start_ids;
        if (start_nodes.empty()) {
            out.elapsed_ms = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - t0).count();
            return Result<GraphTraverseResult>::success(std::move(out));
        }

        const uint16_t mask = relations_to_mask(query.relations);
        auto tr = graph_.traverse_nodes(start_nodes, query.direction, mask,
                                        query.max_depth, query.max_nodes, query.include_start);
        if (!tr) return Result<GraphTraverseResult>::error(tr.status, tr.error_message);

        auto resolve_memid = [&](uint32_t nid) -> std::string {
            auto it = node_to_memid.find(nid);
            if (it != node_to_memid.end()) return it->second;
            auto loc = coord_db_.find_location_by_node_id(nid);
            if (loc) {
                node_to_memid[nid] = loc.value.memory_id;
                return loc.value.memory_id;
            }
            return {};
        };

        std::unordered_set<uint32_t> kept_nodes(start_nodes.begin(), start_nodes.end());
        for (const auto& nv : tr.value.nodes) {
            auto loc_res = coord_db_.find_location_by_node_id(nv.node_id);
            if (!loc_res) continue;
            const auto& loc = loc_res.value;
            node_to_memid[nv.node_id] = loc.memory_id;

            const bool is_archived = (loc.lifecycle_status == "archived" ||
                                      loc.lifecycle_status == "archived_cold");
            if (is_archived && !query.include_archived) continue;

            auto rec_res = shards_.get_record(loc.storage_group, loc.memory_id);
            if (!rec_res) continue;
            templates_.apply_missing_defaults(rec_res.value.system.template_id, rec_res.value);

            kept_nodes.insert(nv.node_id);
            out.nodes.push_back({
                nv.depth,
                nv.via_relation,
                resolve_memid(nv.from_node_id),
                std::move(rec_res.value)
            });
        }

        for (const auto& e : tr.value.edges) {
            if (!kept_nodes.count(e.src_node_id) || !kept_nodes.count(e.dst_node_id)) continue;
            out.edges.push_back({
                resolve_memid(e.src_node_id),
                resolve_memid(e.dst_node_id),
                e.relation,
                e.origin_ep_node_id ? resolve_memid(e.origin_ep_node_id) : std::string(),
                e.created_at
            });
        }

        out.elapsed_ms = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - t0).count();
        return Result<GraphTraverseResult>::success(std::move(out));
    }

    // =========================================================================
    // 7. MAINTENANCE & STATS
    // =========================================================================
    Result<void> rebuild_search_index() {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!open_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MemoryStore belum dibuka");
        if (!embedder_ || !embedder_->ready()) {
            return Result<void>::error(MemoryStatus::ErrorEmbeddingNotReady,
                                       "Embedding adapter belum siap untuk rebuild_search_index");
        }
        if (!search_index_.is_open()) {
            FingerprintGuard guard(cfg_.storage_dir);
            if (auto r = search_index_.open(guard.search_index_dir(), cfg_, embedder_->dimension()); !r) {
                return r;
            }
        }
        const uint64_t next_gen = index_generation_ + 1;
        return rebuild_search_index_locked(next_gen);
    }

    const TemplateRegistry& templates() const { return templates_; }

    MemoryStats stats() const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        MemoryStats s;
        if (!open_) return s;
        (void)coord_db_.fill_stats(s);
        const auto gs = graph_.stats();
        s.total_graph_edges      = gs.total_directed_edges;
        s.total_csr_chunks       = gs.total_chunks;
        s.search_index_ram_bytes = search_index_.estimated_ram_bytes();
        s.read_only_mode         = read_only_mode_;
        return s;
    }

private:
    static MemoryLocation make_location(const MemoryRecord& rec, bool searchable) {
        MemoryLocation loc;
        loc.memory_id        = rec.system.memory_id;
        loc.node_id          = rec.system.node_id;
        loc.template_id      = rec.system.template_id;
        loc.storage_group    = rec.system.storage_group;
        loc.layer            = rec.system.layer;
        loc.searchable       = searchable;
        loc.lifecycle_status = rec.system.lifecycle_status;
        loc.supersede_depth  = rec.system.supersede_depth;
        loc.has_conflict     = rec.system.has_conflict;
        loc.epistemic        = rec.system.epistemic;
        loc.updated_at       = rec.system.updated_at;
        return loc;
    }

    void close_locked() {
        search_index_.close();
        graph_.reset();
        shards_.close();
        coord_db_.close();
        open_           = false;
        read_only_mode_ = false;
    }

    Result<std::vector<float>> resolve_embedding_locked(const std::string& template_id,
                                                        const MemoryRecord& rec,
                                                        const std::vector<float>* precomputed) const {
        const int32_t expected_dim = embedder_ ? embedder_->dimension() : 0;
        if (precomputed != nullptr) {
            if (!valid_embedding(*precomputed, expected_dim)) {
                return Result<std::vector<float>>::error(MemoryStatus::ErrorValidationFailed,
                                                         "Vektor embedding tidak valid atau dimensi tidak cocok");
            }
            return Result<std::vector<float>>::success(*precomputed);
        }
        if (!embedder_ || !embedder_->ready()) {
            return Result<std::vector<float>>::error(MemoryStatus::ErrorEmbeddingNotReady,
                                                     "Embedding adapter belum siap");
        }
        const std::string text = templates_.extract_embed_text(template_id, rec);
        if (text.empty()) {
            return Result<std::vector<float>>::error(MemoryStatus::ErrorValidationFailed,
                                                     "embed_fields menghasilkan teks kosong");
        }
        auto vec = embedder_->embed(text);
        if (!valid_embedding(vec, expected_dim)) {
            return Result<std::vector<float>>::error(MemoryStatus::ErrorEmbeddingFailed,
                                                     "Gagal menghasilkan embedding untuk memori");
        }
        return Result<std::vector<float>>::success(std::move(vec));
    }

    Result<MemoryRecord> add_locked(const std::string& template_id,
                                    const Json& input_payload,
                                    const std::vector<float>* precomputed_vec) {
        auto mat = templates_.materialize_and_validate(template_id, input_payload);
        if (!mat) return Result<MemoryRecord>::error(mat.status, mat.error_message);
        const auto* tpl = templates_.find(template_id);

        std::string mem_id;
        uint32_t    node_id = 0;
        if (auto r = coord_db_.allocate_ids(tpl->policy.id_prefix, mem_id, node_id); !r) {
            return Result<MemoryRecord>::error(r.status, r.error_message);
        }

        const int64_t now = now_epoch_ms();
        MemoryRecord rec;
        rec.system.memory_id          = mem_id;
        rec.system.node_id            = node_id;
        rec.system.template_id        = template_id;
        rec.system.storage_group      = tpl->policy.storage_group;
        rec.system.layer              = tpl->policy.layer;
        rec.system.lifecycle_status   = tpl->policy.default_status;
        rec.system.supersede_depth    = 0;
        rec.system.has_conflict       = false;
        rec.system.epistemic          = mat.value.resolved_epistemic;
        rec.system.created_at         = now;
        rec.system.updated_at         = now;
        rec.system.last_reinforced_at = now;
        rec.metadata                  = std::move(mat.value.metadata);
        rec.llm_content               = std::move(mat.value.llm_content);

        std::vector<float> vec;
        const bool should_index = tpl->policy.searchable && (rec.system.lifecycle_status == "active");
        if (should_index) {
            auto vr = resolve_embedding_locked(template_id, rec, precomputed_vec);
            if (!vr) return Result<MemoryRecord>::error(vr.status, vr.error_message);
            vec = std::move(vr.value);
        }

        if (auto r = shards_.put_record(rec.system.storage_group, rec); !r) {
            return Result<MemoryRecord>::error(r.status, r.error_message);
        }
        if (auto r = coord_db_.upsert_location(make_location(rec, tpl->policy.searchable)); !r) {
            (void)shards_.remove_record(rec.system.storage_group, mem_id);
            return Result<MemoryRecord>::error(r.status, r.error_message);
        }
        if (should_index) {
            const auto smeta = templates_.extract_search_metadata(template_id, rec);
            if (auto r = search_index_.upsert_active(rec.system.storage_group, mem_id, vec, smeta); !r) {
                return Result<MemoryRecord>::error(r.status, r.error_message);
            }
        }

        // Auto-link relasi struktural LAM v2 (origin_episode_id, supporting_episode_ids, prev_episode_id)
        sync_structural_links_locked(rec);

        return Result<MemoryRecord>::success(std::move(rec));
    }

    void sync_structural_links_locked(const MemoryRecord& rec) {
        const int64_t now = rec.system.updated_at;
        if (rec.metadata.contains("origin_episode_id") && rec.metadata["origin_episode_id"].is_string()) {
            const std::string ep = rec.metadata["origin_episode_id"].get<std::string>();
            if (!ep.empty()) {
                if (auto loc = coord_db_.find_location(ep); loc && loc.value.node_id != rec.system.node_id) {
                    (void)graph_.add_edge(rec.system.node_id, loc.value.node_id,
                                          RelationType::OriginEpisode, loc.value.node_id, now);
                }
            }
        }
        if (rec.metadata.contains("supporting_episode_ids") && rec.metadata["supporting_episode_ids"].is_array()) {
            for (const auto& item : rec.metadata["supporting_episode_ids"]) {
                if (!item.is_string()) continue;
                const std::string ep = item.get<std::string>();
                if (ep.empty()) continue;
                if (auto loc = coord_db_.find_location(ep); loc && loc.value.node_id != rec.system.node_id) {
                    (void)graph_.add_edge(rec.system.node_id, loc.value.node_id,
                                          RelationType::SupportedByEpisode, loc.value.node_id, now);
                }
            }
        }
        if (rec.metadata.contains("prev_episode_id") && rec.metadata["prev_episode_id"].is_string()) {
            const std::string prev = rec.metadata["prev_episode_id"].get<std::string>();
            if (!prev.empty()) {
                if (auto loc = coord_db_.find_location(prev); loc && loc.value.node_id != rec.system.node_id) {
                    (void)graph_.add_edge(rec.system.node_id, loc.value.node_id,
                                          RelationType::PrevEpisode, 0, now);
                }
            }
        }
    }

    void collect_referenced_episodes_locked(uint32_t atomic_node_id,
                                            std::unordered_set<uint32_t>& out_ep_nodes) const {
        if (!cfg_.auto_archive_orphan_episodes) return;
        const uint16_t mask = relation_bit(RelationType::OriginEpisode) |
                              relation_bit(RelationType::SupportedByEpisode);
        auto nbs = graph_.get_neighbors(atomic_node_id, TraverseDirection::Outgoing, mask);
        if (!nbs) return;
        for (const auto& nb : nbs.value) out_ep_nodes.insert(nb.neighbor_node_id);
    }

    std::vector<std::string> archive_orphan_episodes_locked(const std::unordered_set<uint32_t>& ep_nodes,
                                                            int64_t now) {
        std::vector<std::string> archived;
        if (!cfg_.auto_archive_orphan_episodes || ep_nodes.empty()) return archived;

        const uint16_t mask = relation_bit(RelationType::OriginEpisode) |
                              relation_bit(RelationType::SupportedByEpisode);
        for (uint32_t ep_nid : ep_nodes) {
            auto eploc = coord_db_.find_location_by_node_id(ep_nid);
            if (!eploc || eploc.value.layer != MemoryLayer::Deep ||
                eploc.value.lifecycle_status != "active_deep") {
                continue;
            }
            auto incoming = graph_.get_neighbors(ep_nid, TraverseDirection::Incoming, mask);
            if (!incoming) continue;

            bool has_active_atomic = false;
            for (const auto& nb : incoming.value) {
                auto aloc = coord_db_.find_location_by_node_id(nb.neighbor_node_id);
                if (aloc && aloc.value.lifecycle_status == "active") {
                    has_active_atomic = true;
                    break;
                }
            }
            if (!has_active_atomic) {
                auto ep_rec = shards_.get_record(eploc.value.storage_group, eploc.value.memory_id);
                if (ep_rec) {
                    ep_rec.value.system.lifecycle_status = "archived_cold";
                    ep_rec.value.system.updated_at       = now;
                    (void)coord_db_.update_status(eploc.value.memory_id, "archived_cold", 0, now);
                    (void)shards_.update_system_fields(eploc.value.storage_group, ep_rec.value.system);
                    archived.push_back(eploc.value.memory_id);
                }
            }
        }
        return archived;
    }

    void refresh_conflict_flag_locked(uint32_t node_id, int64_t now) {
        auto loc_res = coord_db_.find_location_by_node_id(node_id);
        if (!loc_res) return;
        const auto& loc = loc_res.value;

        auto has_c = graph_.has_any_edge(node_id, TraverseDirection::Both,
                                         relation_bit(RelationType::Contradicts));
        if (!has_c) return;
        const bool flag = has_c.value;
        if (flag == loc.has_conflict) return;

        (void)coord_db_.set_has_conflict(loc.memory_id, flag, now);
        auto rec_res = shards_.get_record(loc.storage_group, loc.memory_id);
        if (rec_res) {
            rec_res.value.system.has_conflict = flag;
            rec_res.value.system.updated_at   = now;
            (void)shards_.update_system_fields(loc.storage_group, rec_res.value.system);
            if (loc.searchable && loc.lifecycle_status == "active" && search_index_.is_open()) {
                // Pertahankan vektor yang ada, perbarui metadata has_conflict di search_index
                auto vec_res = resolve_embedding_locked(rec_res.value.system.template_id,
                                                        rec_res.value, nullptr);
                if (vec_res) {
                    const auto smeta = templates_.extract_search_metadata(
                        rec_res.value.system.template_id, rec_res.value);
                    (void)search_index_.upsert_active(loc.storage_group, loc.memory_id,
                                                      vec_res.value, smeta);
                }
            }
        }
    }

    Result<void> rebuild_search_index_locked(uint64_t next_generation) {
        FingerprintGuard guard(cfg_.storage_dir);
        const auto groups = templates_.searchable_storage_groups();
        const auto target = FingerprintGuard::build_expected(
            embedder_->identity(), cfg_, groups, next_generation, "ready");

        // Fase 1: tandai rebuilding secara atomik (aman terhadap crash mendadak)
        if (auto r = guard.begin_rebuild(target, next_generation); !r) return r;
        if (auto r = search_index_.clear_and_reset_all_files(); !r) return r;

        for (const auto& grp : groups) {
            auto recs = shards_.list_records(grp, "active");
            if (!recs) return Result<void>::error(recs.status, recs.error_message);
            if (recs.value.empty()) continue;

            std::vector<std::string> texts;
            std::vector<size_t>      indices;
            texts.reserve(recs.value.size());
            indices.reserve(recs.value.size());

            for (size_t i = 0; i < recs.value.size(); ++i) {
                const auto* tpl = templates_.find(recs.value[i].system.template_id);
                if (!tpl || !tpl->policy.searchable) continue;
                std::string t = templates_.extract_embed_text(recs.value[i].system.template_id, recs.value[i]);
                if (t.empty()) continue;
                texts.push_back(std::move(t));
                indices.push_back(i);
            }
            if (texts.empty()) continue;

            auto embs = embedder_->embed_batch(texts);
            if (embs.size() != texts.size()) {
                return Result<void>::error(MemoryStatus::ErrorEmbeddingFailed,
                                           "embed_batch gagal saat rebuild_search_index pada grup '" + grp + "'");
            }
            for (size_t k = 0; k < indices.size(); ++k) {
                if (!valid_embedding(embs[k], embedder_->dimension())) {
                    return Result<void>::error(MemoryStatus::ErrorEmbeddingFailed,
                                               "Vektor tidak valid saat rebuild_search_index");
                }
                const auto& rec = recs.value[indices[k]];
                const auto smeta = templates_.extract_search_metadata(rec.system.template_id, rec);
                if (auto r = search_index_.upsert_active(grp, rec.system.memory_id, embs[k], smeta); !r) {
                    return r;
                }
            }
        }

        if (auto r = search_index_.flush_all(); !r) return r;

        // Fase 2: tandai manifest ready secara atomik
        if (auto r = guard.finish_rebuild(target, next_generation); !r) return r;

        index_generation_ = next_generation;
        read_only_mode_   = false;
        return Result<void>::success();
    }

    Result<MemorySearchResult> search_vector_locked(const std::vector<float>& qvec,
                                                    const MemorySearchQuery& query) const {
        if (query.anchor_scope.active()) {
            return search_anchor_locked(&qvec, query);
        }

        const auto t0 = std::chrono::steady_clock::now();
        const std::vector<std::string> target_groups = query.storage_groups.empty()
                                                           ? templates_.searchable_storage_groups()
                                                           : query.storage_groups;

        auto vr = search_index_.search_groups(
            qvec, target_groups, query.top_k, query.min_score, query.template_ids, query.filters);
        if (!vr) return Result<MemorySearchResult>::error(vr.status, vr.error_message);

        MemorySearchResult out;
        out.total_scanned        = vr.value.total_scanned;
        out.searched_groups      = std::move(vr.value.searched_groups);
        out.anchor_scope_applied = false;
        out.hits.reserve(vr.value.candidates.size());

        for (const auto& c : vr.value.candidates) {
            auto rec_res = shards_.get_record(c.storage_group, c.memory_id);
            if (!rec_res) continue;
            templates_.apply_missing_defaults(rec_res.value.system.template_id, rec_res.value);
            out.hits.push_back({c.score, c.storage_group, std::nullopt, std::move(rec_res.value)});
        }

        out.elapsed_ms = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - t0).count();
        return Result<MemorySearchResult>::success(std::move(out));
    }

    Result<MemorySearchResult> search_anchor_locked(const std::vector<float>* qvec,
                                                    const MemorySearchQuery& query) const {
        const auto t0 = std::chrono::steady_clock::now();
        const auto& scope = query.anchor_scope;

        MemorySearchResult out;
        out.anchor_scope_applied = true;
        out.anchor_ids           = scope.anchor_ids;

        std::vector<uint32_t> start_nodes;
        std::unordered_map<uint32_t, std::string> node_to_memid;
        for (const auto& aid : scope.anchor_ids) {
            auto loc = coord_db_.find_location(aid);
            if (loc) {
                start_nodes.push_back(loc.value.node_id);
                node_to_memid[loc.value.node_id] = loc.value.memory_id;
            }
        }
        if (start_nodes.empty() || query.top_k == 0) {
            out.elapsed_ms = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - t0).count();
            return Result<MemorySearchResult>::success(std::move(out));
        }

        auto tr = graph_.traverse_nodes(start_nodes, scope.direction,
                                        relations_to_mask(scope.relations),
                                        scope.max_hops, scope.max_candidates, scope.include_anchors);
        if (!tr) return Result<MemorySearchResult>::error(tr.status, tr.error_message);

        auto resolve_memid = [&](uint32_t nid) -> std::string {
            auto it = node_to_memid.find(nid);
            if (it != node_to_memid.end()) return it->second;
            auto loc = coord_db_.find_location_by_node_id(nid);
            if (loc) {
                node_to_memid[nid] = loc.value.memory_id;
                return loc.value.memory_id;
            }
            return {};
        };

        std::unordered_map<std::string, AnchorTrace> trace_by_id;
        std::vector<ScopedCandidateRef> indexed_cands;
        std::vector<MemoryLocation>     unindexed_locs;
        std::unordered_set<std::string> group_filter(query.storage_groups.begin(), query.storage_groups.end());

        for (const auto& nv : tr.value.nodes) {
            auto loc_res = coord_db_.find_location_by_node_id(nv.node_id);
            if (!loc_res) continue;
            const auto& loc = loc_res.value;
            node_to_memid[nv.node_id] = loc.memory_id;

            if (!group_filter.empty() && !group_filter.count(loc.storage_group)) continue;
            if (!query.template_ids.empty() &&
                std::find(query.template_ids.begin(), query.template_ids.end(), loc.template_id) ==
                    query.template_ids.end()) {
                continue;
            }

            const bool is_active_surface = (loc.lifecycle_status == "active");
            const bool is_active_deep    = (loc.lifecycle_status == "active_deep");
            if (!scope.allow_non_active && !is_active_surface && !(qvec == nullptr && is_active_deep)) {
                continue;
            }

            trace_by_id[loc.memory_id] = AnchorTrace{
                resolve_memid(nv.origin_anchor_node_id),
                nv.depth,
                nv.via_relation,
                resolve_memid(nv.from_node_id)
            };

            if (qvec != nullptr && loc.searchable && is_active_surface && search_index_.is_open()) {
                indexed_cands.push_back({loc.memory_id, loc.storage_group});
            } else {
                unindexed_locs.push_back(loc);
            }
        }

        // Mode A: Semantic ranking di dalam sub-graf asosiasi anchor
        if (qvec != nullptr) {
            struct ScoredHit {
                float       score;
                std::string memory_id;
                std::string storage_group;
                std::optional<MemoryRecord> already_loaded;
            };
            std::vector<ScoredHit> scored;
            std::unordered_set<std::string> groups_seen;

            if (!indexed_cands.empty()) {
                auto sr = search_index_.score_scoped_candidates(
                    *qvec, indexed_cands, query.top_k, query.min_score, query.template_ids, query.filters);
                if (!sr) return Result<MemorySearchResult>::error(sr.status, sr.error_message);
                out.total_scanned += sr.value.total_scanned;
                for (const auto& g : sr.value.searched_groups) groups_seen.insert(g);
                for (const auto& c : sr.value.candidates) {
                    scored.push_back({c.score, c.memory_id, c.storage_group, std::nullopt});
                }
            }

            // Opsional: fallback embed on-the-fly untuk kandidat unindexed (superseded/episode)
            if (scope.fallback_embed_unindexed && !unindexed_locs.empty() && embedder_ && embedder_->ready()) {
                for (const auto& loc : unindexed_locs) {
                    auto rec_res = shards_.get_record(loc.storage_group, loc.memory_id);
                    if (!rec_res) continue;
                    templates_.apply_missing_defaults(rec_res.value.system.template_id, rec_res.value);
                    if (!record_matches_filters(templates_, rec_res.value, query.template_ids, query.filters)) {
                        continue;
                    }
                    std::string text = templates_.extract_embed_text(loc.template_id, rec_res.value);
                    if (text.empty()) {
                        // Fallback untuk Episode (yang embed_fields-nya kosong): gabungkan title + summary
                        if (rec_res.value.llm_content.contains("title") &&
                            rec_res.value.llm_content["title"].is_string()) {
                            text += rec_res.value.llm_content["title"].get<std::string>();
                        }
                        if (rec_res.value.llm_content.contains("summary") &&
                            rec_res.value.llm_content["summary"].is_string()) {
                            if (!text.empty()) text += "\n";
                            text += rec_res.value.llm_content["summary"].get<std::string>();
                        }
                    }
                    if (text.empty()) continue;
                    auto emb = embedder_->embed(text);
                    if (!valid_embedding(emb, embedder_->dimension())) continue;
                    ++out.total_scanned;
                    groups_seen.insert(loc.storage_group);
                    const float sc = SearchIndexManager::compute_similarity(*qvec, emb, cfg_.distance_metric);
                    if (sc >= query.min_score) {
                        scored.push_back({sc, loc.memory_id, loc.storage_group, std::move(rec_res.value)});
                    }
                }
            }

            out.searched_groups.assign(groups_seen.begin(), groups_seen.end());
            std::sort(out.searched_groups.begin(), out.searched_groups.end());

            std::sort(scored.begin(), scored.end(), [](const ScoredHit& a, const ScoredHit& b) {
                if (a.score != b.score) return a.score > b.score;
                return a.memory_id < b.memory_id;
            });
            if (scored.size() > query.top_k) scored.resize(query.top_k);

            for (auto& item : scored) {
                MemoryRecord rec;
                if (item.already_loaded.has_value()) {
                    rec = std::move(*item.already_loaded);
                } else {
                    auto rr = shards_.get_record(item.storage_group, item.memory_id);
                    if (!rr) continue;
                    templates_.apply_missing_defaults(rr.value.system.template_id, rr.value);
                    rec = std::move(rr.value);
                }
                out.hits.push_back({item.score, item.storage_group, trace_by_id[item.memory_id], std::move(rec)});
            }
        } else {
            // Mode B: Anchor-only filter tanpa query teks/vektor (urut hop_depth ASC, updated_at DESC)
            std::unordered_set<std::string> groups_seen;
            for (const auto& loc : unindexed_locs) {
                auto rr = shards_.get_record(loc.storage_group, loc.memory_id);
                if (!rr) continue;
                templates_.apply_missing_defaults(rr.value.system.template_id, rr.value);
                ++out.total_scanned;
                groups_seen.insert(loc.storage_group);
                if (!record_matches_filters(templates_, rr.value, query.template_ids, query.filters)) {
                    continue;
                }
                const auto& trace = trace_by_id[loc.memory_id];
                const float hop_score = 1.0f / (1.0f + static_cast<float>(trace.hop_depth));
                out.hits.push_back({hop_score, loc.storage_group, trace, std::move(rr.value)});
            }
            out.searched_groups.assign(groups_seen.begin(), groups_seen.end());
            std::sort(out.searched_groups.begin(), out.searched_groups.end());

            std::sort(out.hits.begin(), out.hits.end(), [](const SearchHit& a, const SearchHit& b) {
                const int ha = a.anchor_trace ? a.anchor_trace->hop_depth : 0;
                const int hb = b.anchor_trace ? b.anchor_trace->hop_depth : 0;
                if (ha != hb) return ha < hb;
                return a.record.system.updated_at > b.record.system.updated_at;
            });
            if (out.hits.size() > query.top_k) out.hits.resize(query.top_k);
        }

        out.elapsed_ms = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - t0).count();
        return Result<MemorySearchResult>::success(std::move(out));
    }

    mutable std::shared_mutex     rw_mutex_;
    MemoryConfig                  cfg_;
    MemoryEmbeddingAdapter::Ptr   embedder_;
    TemplateRegistry              templates_;
    MainCoordinatorDB             coord_db_;
    HcsrGraphIndex                graph_;
    mutable ShardStoreManager     shards_;
    mutable SearchIndexManager    search_index_;
    bool                          open_             = false;
    bool                          read_only_mode_   = false;
    uint64_t                      index_generation_ = 1;
};

// =============================================================================
// WRAPPER PUBLIK
// =============================================================================

MemoryStore::MemoryStore() : impl_(std::make_unique<Impl>()) {}
MemoryStore::~MemoryStore() = default;

Result<void> MemoryStore::open(const MemoryConfig& config, MemoryEmbeddingAdapter::Ptr embedder) {
    return impl_->open(config, std::move(embedder));
}

Result<void> MemoryStore::open(const std::string& config_json_path, MemoryEmbeddingAdapter::Ptr embedder) {
    try {
        MemoryConfig cfg = load_memory_config(config_json_path);
        return impl_->open(cfg, std::move(embedder));
    } catch (const std::exception& e) {
        return Result<void>::error(MemoryStatus::ErrorInvalidConfig, e.what());
    }
}

Result<void> MemoryStore::flush() { return impl_->flush(); }
void MemoryStore::close() { impl_->close(); }
bool MemoryStore::is_open() const { return impl_->is_open(); }
bool MemoryStore::is_read_only() const { return impl_->is_read_only(); }

Result<MemoryRecord> MemoryStore::add(const std::string& template_id, const Json& input_payload) {
    return impl_->add(template_id, input_payload, nullptr);
}

Result<MemoryRecord> MemoryStore::add(const std::string& template_id,
                                      const Json& input_payload,
                                      const std::vector<float>& embedding) {
    return impl_->add(template_id, input_payload, &embedding);
}

Result<MemoryRecord> MemoryStore::overwrite(const std::string& memory_id,
                                            const Json& updated_payload,
                                            const std::string& new_template_id) {
    return impl_->overwrite(memory_id, updated_payload, new_template_id, nullptr);
}

Result<MemoryRecord> MemoryStore::overwrite(const std::string& memory_id,
                                            const Json& updated_payload,
                                            const std::vector<float>& embedding,
                                            const std::string& new_template_id) {
    return impl_->overwrite(memory_id, updated_payload, new_template_id, &embedding);
}

Result<SupersedeResult> MemoryStore::supersede(const std::string& old_memory_id,
                                               const Json& replacement_payload,
                                               const std::string& new_template_id) {
    return impl_->supersede(old_memory_id, replacement_payload, new_template_id, nullptr);
}

Result<SupersedeResult> MemoryStore::supersede(const std::string& old_memory_id,
                                               const Json& replacement_payload,
                                               const std::vector<float>& embedding,
                                               const std::string& new_template_id) {
    return impl_->supersede(old_memory_id, replacement_payload, new_template_id, &embedding);
}

Result<DeleteResult> MemoryStore::archive(const std::string& memory_id) {
    return impl_->archive(memory_id);
}

Result<DeleteResult> MemoryStore::remove(const std::string& memory_id) {
    return impl_->remove(memory_id);
}

Result<MemoryRecord> MemoryStore::get(const std::string& memory_id) const {
    return impl_->get(memory_id);
}

Result<MemoryLocation> MemoryStore::locate(const std::string& memory_id) const {
    return impl_->locate(memory_id);
}

Result<MemorySearchResult> MemoryStore::search(const std::string& query_text,
                                               const MemorySearchQuery& query) const {
    return impl_->search_text(query_text, query);
}

Result<MemorySearchResult> MemoryStore::search(const std::vector<float>& query_vector,
                                               const MemorySearchQuery& query) const {
    return impl_->search_vector(query_vector, query);
}

Result<MemorySearchResult> MemoryStore::search_by_anchor(const MemorySearchQuery& query) const {
    return impl_->search_by_anchor(query);
}

Result<MemoryLink> MemoryStore::link(const std::string& source_id,
                                     const std::string& target_id,
                                     RelationType relation,
                                     const std::string& origin_episode_id) {
    return impl_->link(source_id, target_id, relation, origin_episode_id);
}

Result<bool> MemoryStore::unlink(const std::string& source_id,
                                 const std::string& target_id,
                                 RelationType relation) {
    return impl_->unlink(source_id, target_id, relation);
}

Result<GraphTraverseResult> MemoryStore::traverse(const std::vector<std::string>& start_ids,
                                                  const GraphQuery& query) const {
    return impl_->traverse(start_ids, query);
}

Result<GraphTraverseResult> MemoryStore::get_supersede_chain(const std::string& memory_id,
                                                             int max_depth) const {
    GraphQuery q;
    q.relations        = {RelationType::Supersedes};
    q.direction        = TraverseDirection::Outgoing;
    q.max_depth        = max_depth;
    q.max_nodes        = 32;
    q.include_start    = false;
    q.include_archived = true;
    return impl_->traverse({memory_id}, q);
}

Result<GraphTraverseResult> MemoryStore::get_conflicts(const std::string& memory_id) const {
    GraphQuery q;
    q.relations        = {RelationType::Contradicts};
    q.direction        = TraverseDirection::Both;
    q.max_depth        = 1;
    q.max_nodes        = 32;
    q.include_start    = false;
    q.include_archived = false;
    return impl_->traverse({memory_id}, q);
}

const TemplateRegistry& MemoryStore::templates() const { return impl_->templates(); }

std::string MemoryStore::render_record(const MemoryRecord& record) const {
    return impl_->templates().render_record(record);
}

std::string MemoryStore::render_records(const std::vector<MemoryRecord>& records,
                                        const std::string& separator) const {
    std::string out;
    for (size_t i = 0; i < records.size(); ++i) {
        if (i > 0) out += separator;
        out += render_record(records[i]);
    }
    return out;
}

Result<void> MemoryStore::rebuild_search_index() { return impl_->rebuild_search_index(); }
MemoryStats  MemoryStore::stats() const { return impl_->stats(); }

} // namespace simulacrum::memory
