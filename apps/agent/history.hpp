#pragma once
#include "contextus/contextus.hpp"
#include "machina/request.hpp"
#include <deque>
#include <stdexcept>
#include <utility>

namespace simulacrum::agent {
class History {
    static constexpr size_t limit = 6;
    std::deque<std::pair<std::string, std::string>> turns;

public:
    void commit(const std::string& input, const std::string& reply) {
        turns.emplace_back(input, reply);
        if (turns.size() > limit) turns.pop_front();
    }

    machina::ChatInput prepare(const std::string& input, size_t budget) const {
        // Conservative byte estimates include room for role delimiters.
        constexpr size_t overhead = 16;
        if (input.empty() || input.size() + overhead > budget)
            throw std::invalid_argument("Pesan kosong atau melebihi batas konteks.");
        contextus::Contextus context;
        contextus::Profile profile{"chat", budget - input.size() - overhead, {{"history", limit}}};
        for (size_t i = 0; i < turns.size(); ++i) {
            const auto& [question, answer] = turns[i];
            context.upsert({std::to_string(i), "history", question,
                            question.size() + answer.size() + 2 * overhead, static_cast<int>(i)});
        }
        const auto selected = context.assemble(profile, 0);
        machina::ChatInput chat;
        for (auto it = selected.entries.rbegin(); it != selected.entries.rend(); ++it) {
            chat.messages.push_back({"user", it->content});
            chat.messages.push_back({"assistant", turns.at(std::stoul(it->id)).second});
        }
        chat.messages.push_back({"user", input});
        return chat;
    }
};
}
