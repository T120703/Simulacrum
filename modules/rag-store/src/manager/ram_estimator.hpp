#pragma once

#include "rag-store/store_config.hpp"

#include <cstddef>
#include <string>

namespace simulacrum::rag {

size_t estimate_needed_ram_for_open(const std::string& db_path, const StoreConfig& cfg);

} // namespace simulacrum::rag
