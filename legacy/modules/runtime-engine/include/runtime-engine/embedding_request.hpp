#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::engine {

struct EmbeddingRequest {
    std::string text;
    std::string prompt;
    std::unordered_map<std::string, std::string> variables;

    std::string render() const {
        if (prompt.empty()) return text;

        std::string result;
        result.reserve(prompt.size() + text.size());

        size_t i = 0;
        while (i < prompt.size()) {
            if (prompt[i] == '{') {
                const size_t close = prompt.find('}', i + 1);
                if (close != std::string::npos) {
                    const std::string key = prompt.substr(i + 1, close - (i + 1));
                    if (key == "text") {
                        result += text;
                        i = close + 1;
                        continue;
                    }
                    auto it = variables.find(key);
                    if (it != variables.end()) {
                        result += it->second;
                        i = close + 1;
                        continue;
                    }
                }
            }
            result.push_back(prompt[i]);
            ++i;
        }

        return result;
    }

    bool valid() const { return !text.empty(); }
};

struct BatchEmbeddingRequest {
    std::vector<EmbeddingRequest> requests;
    bool valid() const { return !requests.empty(); }
};

} // namespace simulacrum::engine
