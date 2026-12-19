#pragma once
#include "consilium/voluntas/voluntas_types.hpp"
#include <string>
#include <vector>
namespace simulacrum::consilium::voluntas {
bool parse_agenda_batch_json(const std::string&, std::vector<AgendaBatchEntry>&, std::string* = nullptr);
bool serialize_agenda_json(const std::vector<AgendaItem>&, std::string&, std::string* = nullptr);
} // namespace simulacrum::consilium::voluntas
