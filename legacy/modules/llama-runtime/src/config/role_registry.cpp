#include "config/role_registry.hpp"
#include <iostream>

namespace agent::config {

// =========================================================================
// CONSTRUCTOR
// =========================================================================
RoleRegistry::RoleRegistry(std::shared_ptr<ConfigHierarchy> hierarchy)
    : hierarchy_(std::move(hierarchy)) {
    if (!hierarchy_) {
        throw std::invalid_argument("[RoleRegistry] ConfigHierarchy tidak boleh nullptr");
    }
    max_active_roles_ = hierarchy_->global().max_active_roles;
    std::cout << "[RoleRegistry] Diinisialisasi dengan " 
              << hierarchy_->list_roles().size() << " role(s) dari ConfigHierarchy.\n";
}

// =========================================================================
// ROLE ACCESS API
// =========================================================================
bool RoleRegistry::has_role(const std::string& role_name) const {
    return hierarchy_->has_role(role_name);
}

bool RoleRegistry::is_role_active(const std::string& role_name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_sessions_.find(role_name) != active_sessions_.end();
}

std::vector<std::string> RoleRegistry::list_roles() const {
    return hierarchy_->list_roles();
}

const RoleProfile& RoleRegistry::get_profile(const std::string& role_name) const {
    return hierarchy_->role(role_name);
}

std::string RoleRegistry::get_prompt(const std::string& role_name, const std::string& key) const {
    if (!hierarchy_->has_role(role_name)) return "";
    const auto& profile = hierarchy_->role(role_name);
    return profile.prompts.get(key);
}

// =========================================================================
// SESSION MANAGEMENT API
// =========================================================================
runtime::ExecutionContext& RoleRegistry::get_context(const std::string& role_name) {
    std::lock_guard<std::mutex> lock(mutex_);

    // 1. Jika sesi sudah aktif, promosikan ke #1 (MRU) dan kembalikan
    auto it = active_sessions_.find(role_name);
    if (it != active_sessions_.end()) {
        touch_role_internal(role_name);
        return *it->second.context;
    }

    // 2. Pastikan role terdaftar di ConfigHierarchy
    if (!hierarchy_->has_role(role_name)) {
        throw std::runtime_error("[RoleRegistry] Peran tidak terdaftar: " + role_name);
    }

    // 3. Evict LRU jika kuota penuh
    evict_lru_if_needed();

    // 4. Ambil manifest dari ConfigHierarchy (sudah di-merge dari 3 level!)
    const auto& profile = hierarchy_->role(role_name);
    const auto& mf      = profile.manifest;

    // 5. Acquire model dari pool bersama
    auto model = acquire_model_instance(mf.model_cfg.model_path, mf.model_cfg);

    // 6. Buat ExecutionContext baru dengan config yang SUDAH LENGKAP
    auto context = std::make_unique<runtime::ExecutionContext>(
        model, mf.ctx_cfg, mf.smp_cfg, mf.gen_cfg, mf.chat_tmpl_cfg);

    // 7. Simpan sesi aktif
    ActiveRoleSession session;
    session.role_name  = role_name;
    session.model_path = mf.model_cfg.model_path;
    session.model      = model;
    session.context    = std::move(context);

    active_sessions_[role_name] = std::move(session);
    touch_role_internal(role_name);

    std::cout << "[RoleRegistry] Sesi Peran [" << role_name << "] BERHASIL DIAKTIFKAN di RAM.\n";
    return *active_sessions_[role_name].context;
}

void RoleRegistry::touch(const std::string& role_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_sessions_.find(role_name) != active_sessions_.end()) {
        touch_role_internal(role_name);
    }
}

void RoleRegistry::evict_role(const std::string& role_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_sessions_.find(role_name);
    if (it != active_sessions_.end()) {
        active_sessions_.erase(it);
        auto lru_it = lru_iter_map_.find(role_name);
        if (lru_it != lru_iter_map_.end()) {
            lru_queue_.erase(lru_it->second);
            lru_iter_map_.erase(lru_it);
        }
    }
}

// =========================================================================
// MODEL POOL (Shared bobot model antar role)
// =========================================================================
std::shared_ptr<runtime::LlamaModel> RoleRegistry::acquire_model_instance(
        const std::string& model_path, 
        const runtime::ModelConfig& model_cfg) {
    auto it = model_pool_.find(model_path);
    if (it != model_pool_.end()) {
        if (auto existing_model = it->second.lock()) {
            std::cout << "[RoleRegistry Pool] Bobot model (" << model_path 
                      << ") SUDAH ADA di RAM, digunakan bersama (Shared Memory).\n";
            return existing_model;
        }
    }

    std::cout << "[RoleRegistry Pool] Memuat bobot model GGUF baru ke RAM: " 
              << model_path << " ...\n";
    auto new_model = runtime::LlamaModel::load_from_file(model_cfg);
    model_pool_[model_path] = new_model;
    return new_model;
}

// =========================================================================
// LRU HELPERS
// =========================================================================
void RoleRegistry::touch_role_internal(const std::string& role_name) {
    auto it = lru_iter_map_.find(role_name);
    if (it != lru_iter_map_.end()) {
        lru_queue_.erase(it->second);
    }
    lru_queue_.push_front(role_name);
    lru_iter_map_[role_name] = lru_queue_.begin();
}

void RoleRegistry::evict_lru_if_needed() {
    while (active_sessions_.size() >= max_active_roles_ && !lru_queue_.empty()) {
        std::string victim_role = lru_queue_.back();
        lru_queue_.pop_back();
        lru_iter_map_.erase(victim_role);

        auto it = active_sessions_.find(victim_role);
        if (it != active_sessions_.end()) {
            std::cout << "\n\033[1;33m[RoleRegistry LRU Evict] Melepas Sesi Peran [" 
                      << victim_role << "] dari RAM:\033[0m\n";
            std::cout << "  -> \033[33mContext & KV Cache (" 
                      << it->second.context->past_tokens().size() 
                      << " tokens) DIHANCURKAN & DIBEBASKAN!\033[0m\n";

            long use_count = it->second.model.use_count();
            if (use_count <= 2) {
                std::cout << "  -> \033[31mBobot Model GGUF (" << it->second.model_path 
                          << ") TIDAK LAGI DIGUNAKAN peran lain -> BEBAS DARI RAM!\033[0m\n";
            } else {
                std::cout << "  -> \033[32mBobot Model GGUF (" << it->second.model_path 
                          << ") TETAP BERTAHAN DI RAM karena masih dipakai peran lain.\033[0m\n";
            }

            active_sessions_.erase(it);
        }
    }
}

// =========================================================================
// STATUS
// =========================================================================
void RoleRegistry::print_memory_status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::cout << "\n================ [STATUS PENGGUNAAN MEMORI RAM] ================\n";
    std::cout << "Kapasitas Sesi Aktif : " << active_sessions_.size() 
              << " / " << max_active_roles_ << "\n";
    std::cout << "Daftar Peran Aktif (Urutan Prioritas LRU):\n";
    int rank = 1;
    for (const auto& role_name : lru_queue_) {
        const auto& session = active_sessions_.at(role_name);
        std::cout << "  " << rank << ". [" << role_name << "] "
                  << "(Prioritas " << (rank == 1 ? "TERATAS - MRU" : "BAWAH") << ")\n"
                  << "     - KV Cache : " << session.context->past_tokens().size() 
                  << " tokens di RAM\n"
                  << "     - Model    : " << session.model_path 
                  << " (Dipakai bersama oleh " << session.model.use_count() << " sesi)\n";
        rank++;
    }
    if (lru_queue_.empty()) {
        std::cout << "  (Tidak ada peran aktif di RAM)\n";
    }
    std::cout << "=================================================================\n";
}

} // namespace agent::config