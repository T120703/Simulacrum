#pragma once

#include "rag-store/rag_store.hpp"
#include "rag-store/store_manager.hpp"

#include <sqlite3.h>

#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum::rag;

inline void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

inline void exec_sqlite(const std::string& db_path, const char* sql) {
    sqlite3* db = nullptr;
    require(sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK && db,
            "sqlite3_open_v2 test helper gagal");
    char* errmsg = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &errmsg);
    std::string err = errmsg ? errmsg : "";
    if (errmsg) sqlite3_free(errmsg);
    sqlite3_close_v2(db);
    require(rc == SQLITE_OK, "sqlite3_exec test helper gagal: " + err);
}

inline void write_text_file(const std::filesystem::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary);
    require(static_cast<bool>(f), "gagal menulis file test: " + p.string());
    f << content;
}

class TempDirGuard {
public:
    explicit TempDirGuard(std::filesystem::path dir) : dir_(std::move(dir)) {}
    ~TempDirGuard() { std::filesystem::remove_all(dir_); }
    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;
    TempDirGuard(TempDirGuard&&) = default;
    TempDirGuard& operator=(TempDirGuard&&) = default;

    const std::filesystem::path& path() const noexcept { return dir_; }

private:
    std::filesystem::path dir_;
};
