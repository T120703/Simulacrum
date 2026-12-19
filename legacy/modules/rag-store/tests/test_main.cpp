#include "test_helpers.hpp"
#include "test_disk_store.cpp"
#include "test_vector_search.cpp"
#include "test_ephemeral_ram.cpp"
#include "test_store_manager.cpp"
#include "test_config_json.cpp"

int main() {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temp_dir = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
                          ("rag-store-tests-" + std::to_string(unique));
    try {
        std::filesystem::create_directories(temp_dir);
        TempDirGuard guard(temp_dir);

        test_crud_and_lazy_persistence(guard.path());
        test_precisions_and_metrics(guard.path());
        test_metadata_filter_and_dirty_read(guard.path());
        test_pola_b_reject_on_full(guard.path());
        test_manager_lru_and_lease_protection(guard.path());
        test_auto_flush_on_dirty_bytes(guard.path());
        test_db_path_requires_absolute(guard.path());
        test_manager_single_store_id_per_db_file(guard.path());
        test_created_at_consistent_on_update(guard.path());
        test_corrupt_meta_and_sqlite_row_error(guard.path());
        test_manager_default_store_config(guard.path());
        test_acquire_validates_config_on_active_store(guard.path());
        test_json_locale_independent_numbers(guard.path());
        test_busy_timeout_config(guard.path());
        test_pending_writes_insert_then_remove_uncommitted(guard.path());
        test_upsert_batch_incremental_auto_flush(guard.path());
        test_ram_budget_early_validation_and_no_overflow(guard.path());
        test_manager_reconfigure_after_shutdown(guard.path());
        test_manager_flush_protection(guard.path());
        test_dimension_zero_auto_lock_and_reopen(guard.path());
        test_clear_then_upsert_preserves_dimension(guard.path());
        test_auto_flush_on_close_true(guard.path());
        test_ephemeral_ram_zero_disk_and_crud(guard.path());
        test_ephemeral_ram_arena_compaction_and_budget(guard.path());
        test_ephemeral_ram_mlock_and_fallback(guard.path());
        test_manager_protects_ephemeral_from_lru_eviction(guard.path());
        test_manager_acquire_idle_oversized_store_no_uaf(guard.path());
        test_sqlite_flush_rollback_preserves_pending_and_retry_succeeds(guard.path());
        test_ephemeral_ram_evict_oldest_and_oversized_single_entry(guard.path());
        test_ephemeral_json_config(guard.path());

        std::cout << "\n==> SEMUA TEST RAG-STORE LULUS!\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "\n[ERROR] " << e.what() << '\n';
        return 1;
    }
}
