#pragma once
#include "consilium/voluntas/voluntas_engine.hpp"
#include <algorithm>
#include <stdexcept>

namespace simulacrum::consilium::detail {
struct AssistancePolicy {
    static constexpr int iterations = 3;
    static constexpr int timeout_ms = 60000;
    static constexpr const char* session = "lam-assist";

    static bool requested(const std::vector<std::string>& intents) {
        return std::any_of(intents.begin(), intents.end(), [](const auto& name) {
            return name=="chat.reason" || name=="task.plan";
        });
    }

    static bool speaker_allowed(const std::string& name, int pass) {
        return name=="request_thinking" && pass==0;
    }

    static void authorize(voluntas::IVoluntasEngine& engine, const voluntas::AgendaItem& task,
                          int64_t now, int step, const std::string& function) {
        if (step>=iterations || (function=="recall" && step+1>=iterations) ||
            (function!="generate" && function!="recall" && function!="report_result"))
            throw std::runtime_error("Consilium menolak fungsi atau anggaran bantuan.");
        const auto next = engine.select_next(now,session);
        if (!next.has_selection || next.item.id!=task.id || next.item.paused ||
            next.item.status!=voluntas::IntentionStatus::Active ||
            next.item.session_id!=session || next.item.payload!=task.payload ||
            next.item.batch_correlation_id!=task.batch_correlation_id)
            throw std::runtime_error("Bantuan tidak lagi aktif atau kehilangan prioritas.");
    }
};
}
