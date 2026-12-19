#include "rag-store/store_config.hpp"
#include "common/math_utils.hpp"
#include "manager/ram_estimator.hpp"
#include "vector/vector_codec.hpp"

#include <filesystem>
#include <limits>
#include <sqlite3.h>

namespace simulacrum::rag {

size_t estimate_needed_ram_for_open(const std::string& db_path, const StoreConfig& cfg) {
    if (cfg.storage_mode == StorageMode::EphemeralRam) {
        const int32_t dim = cfg.dimension > 0 ? cfg.dimension : 768;
        const size_t initial_slots = (cfg.max_entries > 0) ? std::min<size_t>(64, cfg.max_entries) : 64;
        const size_t per_entry = detail::bytes_per_slot_vector(dim, cfg.precision) + 128;
        const size_t est = sat_add(4096, sat_mul(initial_slots, per_entry));
        return std::min(cfg.max_ram_bytes, est);
    }

    const size_t sqlite_bytes = sat_mul(static_cast<size_t>(cfg.sqlite_cache_kb), 1024);
    const size_t base_ram = sat_add(sqlite_bytes, cfg.flush_threshold_bytes);

    std::error_code ec;
    if (!std::filesystem::is_regular_file(db_path, ec)) {
        const int32_t dim = cfg.dimension > 0 ? cfg.dimension : 768;
        const size_t initial_slots = (cfg.max_entries > 0) ? std::min<size_t>(64, cfg.max_entries) : 64;
        const size_t per_entry = detail::bytes_per_slot_vector(dim, cfg.precision) + 128;
        const size_t est = sat_add(base_ram, sat_mul(initial_slots, per_entry));
        return std::min(cfg.max_ram_bytes, est);
    }

    sqlite3* probe = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &probe, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK || !probe) {
        if (probe) sqlite3_close_v2(probe);
        return cfg.max_ram_bytes;
    }
    if (cfg.sqlite_busy_timeout_ms > 0) {
        sqlite3_busy_timeout(probe, cfg.sqlite_busy_timeout_ms);
    }

    int32_t dim = cfg.dimension;
    VectorPrecision prec = cfg.precision;
    size_t row_count = 0;

    sqlite3_stmt* mstmt = nullptr;
    if (sqlite3_prepare_v2(probe, "SELECT key, value FROM store_meta;", -1, &mstmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(mstmt) == SQLITE_ROW) {
            const char* k = reinterpret_cast<const char*>(sqlite3_column_text(mstmt, 0));
            const char* v = reinterpret_cast<const char*>(sqlite3_column_text(mstmt, 1));
            if (!k || !v) continue;
            std::string ks(k), vs(v);
            if (ks == "dimension") {
                int32_t parsed_dim = 0;
                if (parse_non_negative_int32(vs, parsed_dim)) {
                    dim = parsed_dim;
                }
            } else if (ks == "precision") {
                if (vs == "float16") prec = VectorPrecision::Float16;
                else if (vs == "int8") prec = VectorPrecision::Int8;
                else prec = VectorPrecision::Float32;
            }
        }
        sqlite3_finalize(mstmt);
    }

    sqlite3_stmt* cstmt = nullptr;
    if (sqlite3_prepare_v2(probe, "SELECT COUNT(*) FROM entries;", -1, &cstmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(cstmt) == SQLITE_ROW) {
            row_count = static_cast<size_t>(sqlite3_column_int64(cstmt, 0));
        }
        sqlite3_finalize(cstmt);
    }
    sqlite3_close_v2(probe);

    if (dim <= 0) dim = 768;
    size_t initial_slots = std::max<size_t>(64, row_count);
    if (cfg.max_entries > 0) initial_slots = std::min(initial_slots, cfg.max_entries);

    const size_t per_entry = detail::bytes_per_slot_vector(dim, prec) + 128;
    const size_t est = sat_add(base_ram, sat_mul(initial_slots, per_entry));
    return std::min(cfg.max_ram_bytes, est);
}

} // namespace simulacrum::rag
