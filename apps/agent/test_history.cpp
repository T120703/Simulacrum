#include "history.hpp"

int main() {
    simulacrum::agent::History history;
    for (int i = 0; i < 7; ++i)
        history.commit(std::to_string(i), "reply" + std::to_string(i));
    const auto chat = history.prepare("new", 4096);
    if (chat.messages.size() != 13 || chat.messages.back().content != "new") return 1;
    for (int i = 0; i < 6; ++i) {
        const auto& user = chat.messages[2*i];
        const auto& reply = chat.messages[2*i+1];
        if (user.role != "user" || user.content != std::to_string(i+1) ||
            reply.role != "assistant" || reply.content != "reply" + user.content) return 2;
    }
    const auto small = history.prepare("new", 58);
    if (small.messages.size() != 3 || small.messages.front().content != "6") return 3;
    if (history.prepare("new", 57).messages.size() != 1) return 4;
    try { history.prepare("new", 18); }
    catch (const std::invalid_argument&) { return 0; }
    return 5;
}
