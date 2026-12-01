#pragma once
#include "config/global_config.hpp"
#include "config/role_profile.hpp"
#include "config/config_hierarchy.hpp"   // ← BARU
#include "runtime/model.hpp"
#include "runtime/context.hpp"
#include <string>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <list>

namespace agent::config {

// Satu paket sesi runtime aktif di RAM
struct ActiveRoleSession {
    std::string                                role_name;
    std::string                                model_path;
    std::shared_ptr<runtime::LlamaModel>       model;
    std::unique_ptr<runtime::ExecutionContext> context;
};

// =========================================================================
// ROLE REGISTRY
// =========================================================================
// Bertugas MANAJEMEN SESI RUNTIME (bukan parsing config).
// Menerima ConfigHierarchy yang sudah di-load sebagai sumber kebenaran.
// =========================================================================
class RoleRegistry {
public:
    // =========================================================================
    // CONSTRUCTOR: Terima ConfigHierarchy yang sudah di-load
    // =========================================================================
    explicit RoleRegistry(std::shared_ptr<ConfigHierarchy> hierarchy);

    // =========================================================================
    // ROLE ACCESS API
    // =========================================================================
    bool has_role(const std::string& role_name) const;
    bool is_role_active(const std::string& role_name) const;
    std::vector<std::string> list_roles() const;
    const RoleProfile& get_profile(const std::string& role_name) const;
    std::string get_prompt(const std::string& role_name, const std::string& key = "system") const;

    // =========================================================================
    // SESSION MANAGEMENT API
    // =========================================================================
    // Mendapatkan context aktif (Otomatis load on-demand & eksekusi LRU eviction)
    runtime::ExecutionContext& get_context(const std::string& role_name);

    // Mempromosikan peran ke urutan #1 (Dipanggil saat prefill / generate aktif)
    void touch(const std::string& role_name);

    // Evict manual
    void evict_role(const std::string& role_name);

    // Set batas maksimal peran yang boleh aktif di RAM
    void set_max_active_roles(size_t limit) { max_active_roles_ = limit; }

    // Cetak status pemakaian RAM
    void print_memory_status() const;

    // =========================================================================
    // CONFIG ACCESS API (delegasi ke ConfigHierarchy)
    // =========================================================================
    const FullGlobalConfig& global() const { return hierarchy_->global(); }
    const ConfigHierarchy&  hierarchy() const { return *hierarchy_; }

private:
    std::shared_ptr<runtime::LlamaModel> acquire_model_instance(const std::string& model_path, 
                                                                 const runtime::ModelConfig& model_cfg);
    void touch_role_internal(const std::string& role_name);
    void evict_lru_if_needed();

    // =========================================================================
    // STATE
    // =========================================================================
    std::shared_ptr<ConfigHierarchy> hierarchy_;   // ← SUMBER KEBENARAN CONFIG
    size_t       max_active_roles_ = 3;

    // Sesi peran yang sedang aktif di RAM
    std::unordered_map<std::string, ActiveRoleSession> active_sessions_;

    // Antrean LRU: Depan (MRU) -> Belakang (LRU / kandidat evict)
    std::list<std::string> lru_queue_;
    std::unordered_map<std::string, std::list<std::string>::iterator> lru_iter_map_;

    // Kolam Model: shared antar role yang pakai model_path sama
    std::unordered_map<std::string, std::weak_ptr<runtime::LlamaModel>> model_pool_;

    mutable std::mutex mutex_;
};

} // namespace agent::config