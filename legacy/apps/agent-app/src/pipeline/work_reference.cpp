#include "agent/pipeline/work_reference.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <regex>
#include <unordered_set>

namespace simulacrum::agent {
namespace {
std::string lowercase(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
WorkReference resolve_step(const cognitive::CognitiveStore& store, const cognitive::GoalTask& root,
                           const std::string& text) {
    static const std::regex chapter(R"(\bbab (pertama|kedua|ketiga|[0-9]+)\b)");
    std::smatch requested;
    if (!std::regex_search(text, requested, chapter)) return {root.goal_id, root, {}};
    auto chapter_number = [](std::string number) {
        if (number == "pertama") return std::string("1");
        if (number == "kedua") return std::string("2");
        if (number == "ketiga") return std::string("3");
        return number;
    };
    const auto number = chapter_number(requested[1]);
    std::vector<int64_t> parents{root.goal_id};
    std::unordered_set<int64_t> seen;
    std::vector<cognitive::GoalTask> matches;
    while (!parents.empty()) {
        const auto id = parents.back();
        parents.pop_back();
        if (!seen.insert(id).second) continue;
        for (auto& child : store.list_goals(false, id)) {
            parents.push_back(child.goal_id);
            const auto title = lowercase(child.title);
            std::smatch found;
            if (std::regex_search(title, found, chapter) && chapter_number(found[1]) == number)
                matches.push_back(std::move(child));
        }
    }
    if (matches.size() == 1) return {root.goal_id, matches.front(), {}};
    if (matches.empty()) return {root.goal_id, root, {}};
    std::string question = "Langkah mana yang Anda maksud? Sebutkan nomornya.";
    for (const auto& g : matches) question += "\n#" + std::to_string(g.goal_id) + " " + g.title;
    return {0, {}, question};
}

}

WorkReference resolve_work_reference(const cognitive::CognitiveStore& store, const std::string& session,
                                     const std::string& input) {
    const auto roots = store.session_work_roots(session);
    if (roots.empty()) return {0, {}, "Belum ada pekerjaan tercatat di percakapan ini."};
    const auto text = lowercase(input);
    const auto hash = text.find('#');
    if (hash != std::string::npos) {
        int64_t id = 0;
        const auto* end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data() + hash + 1, end, id);
        if (parsed.ec == std::errc{} && id > 0 && text.find('#', hash + 1) == std::string::npos &&
            (parsed.ptr == end || !std::isalnum(static_cast<unsigned char>(*parsed.ptr)))) {
            auto step = store.get_goal(id);
            auto root = step;
            std::unordered_set<int64_t> visited;
            while (root && root->parent_goal_id && visited.insert(root->goal_id).second)
                root = store.get_goal(root->parent_goal_id);
            if (root && std::any_of(roots.begin(), roots.end(), [&](const auto& g) { return g.goal_id == root->goal_id; }))
                return root->goal_id == id ? resolve_step(store, *root, text) : WorkReference{root->goal_id, step, {}};
        }
        return {0, {}, "Nomor pekerjaan belum teridentifikasi di percakapan ini. Sebutkan satu nomor goal."};
    }

    std::vector<const cognitive::GoalTask*> matches;
    for (const auto& g : roots)
        if (text.find(lowercase(g.title)) != std::string::npos) matches.push_back(&g);
    // A named work item takes precedence over the last reference, including when the name is unknown.
    static const std::regex named(R"(\b(?:laporan|proyek|tugas|pekerjaan|goal)\s+([^?.!,#]+))");
    std::smatch name;
    bool has_name = false;
    if (matches.empty() && std::regex_search(text, name, named)) {
        auto subject = name[1].str();
        subject.erase(subject.find_last_not_of(" \t") + 1);
        static const std::regex qualifier(R"(\s+(?:dulu|lagi)$)");
        subject = std::regex_replace(subject, qualifier, "");
        static const std::regex tail(R"(\s+(?:tadi|itu|tersebut|sekarang)$)");
        subject = std::regex_replace(subject, tail, "");
        has_name = !subject.empty() && subject != "itu" && subject != "tadi" && subject != "tersebut" &&
                   subject != "saya" && subject != "sekarang";
        if (has_name) {
            for (const auto& g : roots)
                if (lowercase(g.title).find(subject) != std::string::npos) matches.push_back(&g);
        }
    }
    if (matches.size() == 1) return resolve_step(store, *matches.front(), text);

    if (matches.empty() && !has_name) {
        auto selected = store.referenced_work(session);
        for (const auto& g : roots)
            if (g.goal_id == selected || roots.size() == 1) return resolve_step(store, g, text);
    }
    std::string question = "Pekerjaan mana yang Anda maksud? Sebutkan nomornya.";
    for (const auto& g : roots) question += "\n#" + std::to_string(g.goal_id) + " " + g.title;
    return {0, {}, question};
}
}
