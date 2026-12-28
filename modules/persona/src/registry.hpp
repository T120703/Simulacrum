#pragma once
#include "persona/persona.hpp"
#include <unordered_map>
#include <utility>

namespace simulacrum::persona::detail {
struct Definition {
    std::string id, family, label, description;
    PAD direction{};
    double sensitivity = 1, decay = 15, modulation = 0, contribution = 0;
    bool habituation = true;
    double rate = .55, minimum = .2, window = 10;
    std::vector<std::pair<double,std::string>> labels;
    std::vector<std::string> tags;
    std::unordered_map<std::string,std::string> sources;
};

struct Registry {
    std::uint64_t revision;
    std::vector<Definition> entries;
    std::unordered_map<std::string,std::size_t> index;
};
std::shared_ptr<const Registry> load(const std::filesystem::path& path);
} // namespace simulacrum::persona::detail
