#pragma once
#include "contextus/contextus.hpp"
#include "machina/request.hpp"
#include <algorithm>
#include <deque>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::agent {
class History {
    static constexpr size_t limit = 6;
    std::deque<std::pair<std::string, std::string>> turns;

    static std::string trim_ws(const std::string& text) {
        const auto left = text.find_first_not_of(" \t\r\n");
        if (left == std::string::npos) return {};
        const auto right = text.find_last_not_of(" \t\r\n");
        return text.substr(left, right - left + 1);
    }

public:
    void commit(const std::string& input, const std::string& reply) {
        turns.emplace_back(input, reply);
        if (turns.size() > limit) turns.pop_front();
    }

    std::vector<std::string> recent_user_inputs(size_t max_turns = limit) const {
        const size_t count = std::min({max_turns, limit, turns.size()});
        std::vector<std::string> out;
        out.reserve(count);
        for (size_t i = turns.size() - count; i < turns.size(); ++i) {
            out.push_back(turns[i].first);
        }
        return out;
    }

    machina::ChatInput prepare(const std::string& input,
                               size_t budget,
                               size_t max_turns = limit,
                               const std::set<std::string>& skip_user_inputs = {}) const {
        // Conservative byte estimates include room for role delimiters.
        constexpr size_t overhead = 16;
        if (input.empty() || input.size() + overhead > budget)
            throw std::invalid_argument("Pesan kosong atau melebihi batas konteks.");
        const size_t effective_limit = std::min(max_turns, limit);
        machina::ChatInput chat;
        if (effective_limit > 0 && !turns.empty()) {
            const size_t start = turns.size() > effective_limit ? turns.size() - effective_limit : 0;
            contextus::Contextus context;
            contextus::Profile profile{"chat", budget - input.size() - overhead, {{"history", effective_limit}}};
            for (size_t i = start; i < turns.size(); ++i) {
                const auto& [question, answer] = turns[i];
                if (!skip_user_inputs.empty() &&
                    (skip_user_inputs.count(question) || skip_user_inputs.count(trim_ws(question)))) {
                    continue;
                }
                context.upsert({std::to_string(i), "history", question,
                                question.size() + answer.size() + 2 * overhead, static_cast<int>(i)});
            }
            const auto selected = context.assemble(profile, 0);
            for (auto it = selected.entries.rbegin(); it != selected.entries.rend(); ++it) {
                chat.messages.push_back({"user", it->content});
                chat.messages.push_back({"assistant", turns.at(std::stoul(it->id)).second});
            }
        }
        chat.messages.push_back({"user", input});
        return chat;
    }
};
}
