#pragma once
#include <string>
#include <vector>

namespace llamaseed {

struct Message {
    std::string role;    // "user" atau "assistant"
    std::string content;
};

class Conversation {
public:
    void add_user(const std::string& content);
    void add_assistant(const std::string& content);
    
    std::vector<Message> recent_turns(int n) const;
    
    void clear();
    size_t size() const;

private:
    std::vector<Message> messages_;
};

} // namespace llamaseed
