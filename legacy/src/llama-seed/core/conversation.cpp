#include "llama-seed/core/conversation.hpp"
#include <algorithm>

namespace llamaseed {

void Conversation::add_user(const std::string& content) {
    messages_.push_back({"user", content});
}

void Conversation::add_assistant(const std::string& content) {
    messages_.push_back({"assistant", content});
}

std::vector<Message> Conversation::recent_turns(int n) const {
    if (n <= 0 || messages_.empty()) return {};
    int start = std::max(0, static_cast<int>(messages_.size()) - n);
    return std::vector<Message>(messages_.begin() + start, messages_.end());
}

void Conversation::clear() {
    messages_.clear();
}

size_t Conversation::size() const {
    return messages_.size();
}

} // namespace llamase