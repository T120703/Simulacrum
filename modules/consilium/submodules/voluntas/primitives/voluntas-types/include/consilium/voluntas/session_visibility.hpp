#pragma once
#include "consilium/voluntas/voluntas_types.hpp"

namespace simulacrum::consilium::voluntas::detail {
inline bool session_visible(const AgendaItem& item, const std::string& session) {
    return item.session_id == session || item.horizon == GoalHorizon::Persistent;
}
}
