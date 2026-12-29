#pragma once
#include "thinking.hpp"
#include "chat-interface/chat_cli.hpp"
#include <chrono>
#include <iomanip>
#include <mutex>
#include <sstream>

namespace simulacrum::agent {

namespace detail {
inline std::string fmt2(double v) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << v;
    return out.str();
}

inline std::string short_id(const std::string& id) {
    const auto slash = id.find('/');
    if (slash == std::string::npos) return id;
    std::string suffix = id.substr(slash + 1);
    if (const auto colon = suffix.rfind(':'); colon != std::string::npos)
        suffix = suffix.substr(colon + 1);
    if (suffix.size() > 8) suffix.resize(8);
    return id.substr(0, slash + 1) + suffix;
}
} // namespace detail

inline std::string format_cognitive_hud(const CognitiveSnapshot& cog, const ThinkingSnapshot& th) {
    std::ostringstream out;
    out << "Thinking: " << th.state;
    if (th.state == "active" && th.active_id > 0) {
        out << " #" << th.active_id << " (" << th.active_step << "/2";
        if (!th.active_mode.empty()) out << " " << th.active_mode;
        out << ")";
    }
    out << " | C:" << detail::fmt2(cog.curiosity)
        << " S:" << detail::fmt2(cog.social)
        << " R:" << detail::fmt2(cog.rest)
        << " | Obj:" << cog.object_total
        << " | Vig:" << detail::fmt2(cog.vigilance);
    return out.str();
}

inline std::string format_status_report(const CognitiveSnapshot& cog, const ThinkingSnapshot& th) {
    std::ostringstream out;
    out << "Thinking: " << th.state << " (open=" << th.open_tasks
        << ", done=" << th.completed_tasks << ", blocked=" << th.blocked_tasks
        << ", assist=" << th.assist_tasks << ", route=" << th.last_route
        << ", intent=" << cog.last_intent << ")\n";
    out << "Persona: " << (cog.profile_id.empty() ? "-" : cog.profile_id)
        << " | vig=" << detail::fmt2(cog.vigilance)
        << " pos=" << detail::fmt2(cog.positive)
        << " neg=" << detail::fmt2(cog.negative);
    out << " curiosity=" << detail::fmt2(cog.curiosity_emotion);
    if (!cog.top_emotion.empty()) out << " (" << cog.top_emotion << ")";
    out << "\n";
    out << "Drives: C=" << detail::fmt2(cog.curiosity)
        << " S=" << detail::fmt2(cog.social)
        << " R=" << detail::fmt2(cog.rest)
        << " | gate=" << (cog.postpone ? "postpone" : cog.affect_rest ? "affect_rest" : "ready") << "\n";
    out << "Objects: " << cog.object_total << "/256 (ranked=" << cog.ranked_objects.size()
        << ", blocked=" << cog.object_blocked << ", dormant=" << cog.object_dormant << ")"
        << " | Memoria: ep=" << cog.episodes << " fact=" << cog.facts << " beh=" << cog.behaviors;
    return out.str();
}

// Bridges Conversation + ThinkingLoop snapshots to ChatCLI Tier 2, Tier 3, and stats HUD.
// Must be driven from the ChatCLI UI thread (after_first_render, idle_tick, commands, delivery).
class CognitiveUIBridge {
public:
    CognitiveUIBridge(ui::ChatCLI& cli, Conversation& conversation, ThinkingLoop& thinking)
        : cli_(cli), conversation_(conversation), thinking_(thinking) {}

    void attach(int tick_ms = 250) {
        if (auto w = cli_.tier2_widget()) w->set_panel_title("Thinking & Consilium");
        if (auto w = cli_.tier3_widget()) w->set_panel_title("Behavior & Drives");
        if (auto sw = cli_.stats_widget()) {
            sw->set_streaming_slot(
                "cognitive",
                [this]() {
                    std::lock_guard lock(hud_mutex_);
                    return hud_line_;
                },
                ui::color::SYSTEM,
                A_DIM,
                3);
        }
        cli_.set_idle_tick_handler([this]() { sync(false); }, tick_ms);
    }

    void sync(bool force = false) {
        const auto now = std::chrono::steady_clock::now();
        const uint64_t rev = conversation_.ui_revision() + thinking_.ui_revision();
        const bool periodic = (now - last_refresh_) >= std::chrono::seconds(2);
        if (!force && rev == last_rev_ && !periodic) return;
        last_rev_ = rev;
        last_refresh_ = now;

        const auto cog = conversation_.cognitive_snapshot();
        const auto th = thinking_.snapshot();
        {
            std::lock_guard lock(hud_mutex_);
            hud_line_ = format_cognitive_hud(cog, th);
        }

        // Tier 2: Thinking & Consilium routing / Voluntas agenda (privacy-preserving).
        std::ostringstream t2_status;
        t2_status << th.state;
        if (th.state == "active" && th.active_id > 0) {
            t2_status << " #" << th.active_id << " (" << th.active_step << "/2";
            if (!th.active_mode.empty()) t2_status << " " << th.active_mode;
            t2_status << ")";
        }
        t2_status << " | open=" << th.open_tasks << " done=" << th.completed_tasks
                  << " blk=" << th.blocked_tasks << " assist=" << th.assist_tasks;
        if (!th.failure.empty()) t2_status << " | err=" << th.failure;

        std::ostringstream t2_route;
        t2_route << "route=" << th.last_route
                 << " | intent=" << cog.last_intent
                 << " | expr=" << cog.last_expression
                 << " | phase=" << cog.last_delivery;

        const std::string t2_key = t2_status.str() + "\n" + t2_route.str() + "\n" + th.agenda;
        if (t2_key != last_tier2_) {
            last_tier2_ = t2_key;
            if (auto w = cli_.tier2_widget()) {
                w->clear();
                w->add_message("thinking", t2_status.str());
                w->add_message("routing", t2_route.str());
                w->add_message("agenda", th.agenda);
                w->render();
            }
        }

        // Tier 3: Persona, Behavior global drives, privacy-preserving motivation objects, Memoria counts.
        std::ostringstream t3_persona;
        t3_persona << (cog.profile_id.empty() ? "-" : cog.profile_id)
                   << " | vig=" << detail::fmt2(cog.vigilance)
                   << " pos=" << detail::fmt2(cog.positive)
                   << " neg=" << detail::fmt2(cog.negative);
        t3_persona << " curiosity=" << detail::fmt2(cog.curiosity_emotion);
        if (!cog.top_emotion.empty()) t3_persona << " [" << cog.top_emotion << "]";

        std::ostringstream t3_drives;
        t3_drives << "C=" << detail::fmt2(cog.curiosity)
                  << " S=" << detail::fmt2(cog.social)
                  << " R=" << detail::fmt2(cog.rest)
                  << " | gate=" << (cog.postpone ? "postpone" : cog.affect_rest ? "affect_rest" : "ready");

        std::ostringstream t3_objects;
        t3_objects << cog.object_total << "/256 (blk=" << cog.object_blocked
                   << ", dorm=" << cog.object_dormant << ")";
        for (const auto& o : cog.ranked_objects) {
            t3_objects << "\n" << detail::short_id(o.id)
                       << " sc=" << detail::fmt2(o.score)
                       << " sal=" << detail::fmt2(o.salience)
                       << " hab=" << detail::fmt2(o.habituation)
                       << " [" << (o.question ? "Q" : "-")
                       << (o.has_desire ? "D" : "-")
                       << (o.has_peer ? "P" : "-")
                       << " C:" << (o.curiosity_done ? "1" : "0")
                       << " S:" << (o.social_done ? "1" : "0") << "]";
        }

        std::ostringstream t3_mem;
        t3_mem << "episodes=" << cog.episodes << " facts=" << cog.facts
               << " behavior=" << cog.behaviors;

        const std::string t3_key = t3_persona.str() + "\n" + t3_drives.str() + "\n" +
                                   t3_objects.str() + "\n" + t3_mem.str();
        if (t3_key != last_tier3_) {
            last_tier3_ = t3_key;
            if (auto w = cli_.tier3_widget()) {
                w->clear();
                w->add_message("persona", t3_persona.str());
                w->add_message("drives", t3_drives.str());
                w->add_message("objects", t3_objects.str());
                w->add_message("memoria", t3_mem.str());
                w->render();
            }
        }
    }

private:
    ui::ChatCLI& cli_;
    Conversation& conversation_;
    ThinkingLoop& thinking_;
    mutable std::mutex hud_mutex_;
    std::string hud_line_ = "Thinking: idle";
    uint64_t last_rev_ = 0;
    std::chrono::steady_clock::time_point last_refresh_{};
    std::string last_tier2_, last_tier3_;
};

} // namespace simulacrum::agent
