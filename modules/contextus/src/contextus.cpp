#include "contextus/contextus.hpp"

#include "memoria/common/path_utils.hpp"
#include <filesystem>
#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

namespace simulacrum::contextus {
namespace {
bool expired(const Entry& entry, Time now) {
    return entry.expires_at && now >= *entry.expires_at;
}
}

void Contextus::upsert(Entry entry) {
    if (entry.id.empty() || entry.source.empty())
        throw std::invalid_argument("Contextus requires an entry ID and source");
    const auto id = entry.id;
    entries_.insert_or_assign(id, std::move(entry));
}

bool Contextus::erase(const std::string& id) {
    return entries_.erase(id) != 0;
}

std::size_t Contextus::prune(Time now) {
    std::size_t removed = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (expired(it->second, now)) {
            it = entries_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

std::vector<Entry> Contextus::snapshot() const {
    std::vector<Entry> result;
    for (const auto& pair : entries_) result.push_back(pair.second);
    return result;
}

Assembly Contextus::assemble(const Profile& profile, Time now) const {
    return assemble(profile, now, {});
}

Assembly Contextus::assemble(const Profile& profile, Time now,
                             const IntentProvider& provider) const {
    return assemble(profile, now, provider, {});
}

Assembly Contextus::assemble(const Profile& profile, Time now, const IntentProvider& provider,
                             const MemoriaProvider& memoria) const {
    return assemble_at(Phase::Input, profile, now, provider, memoria);
}

Assembly Contextus::assemble_at(Phase phase, const Profile& profile, Time now,
                               const IntentProvider& provider, const MemoriaProvider& memoria) const {
    if (phase != Phase::Input && phase != Phase::AfterOutput)
        throw std::invalid_argument("assemble_at requires Input or AfterOutput");
    const auto matches = [phase](Phase configured) {
        return configured == Phase::Both || configured == phase;
    };
    Assembly result;
    result.profile = profile.name;
    std::set<std::string> seen;
    std::vector<const SourceRule*> active;
    for (const auto& rule : profile.sources) {
        if (rule.source.empty() || !seen.insert(rule.source).second)
            throw std::invalid_argument("Contextus profile sources must be nonempty and unique");
        if (rule.intent_sector && rule.use_memoria)
            throw std::invalid_argument("Intent and Memoria require separate rules");
        if (!rule.max_entries) continue;
        if (rule.intent_sector) {
            if (!profile.intent_enabled || !matches(profile.intent_phase)) continue;
            const auto& sector = *rule.intent_sector;
            if (sector.sector_id.empty() || sector.pack_id.empty() || sector.template_id.empty())
                throw std::invalid_argument("Intent requires sector, pack and template IDs");
            if (!provider) throw std::invalid_argument("Intent source requires a provider");
        } else if (rule.use_memoria) {
            if (!profile.memoria_enabled || !matches(profile.memoria_phase)) continue;
            if (!memoria) throw std::invalid_argument("Memoria source requires a provider");
        }
        if ((rule.intent_sector || rule.use_memoria) && profile.memoria_storage_dir.empty())
            throw std::invalid_argument("Active providers require a Memoria storage directory");
        active.push_back(&rule);
    }
    std::set<std::string> transient_ids;
    for (const auto* selected : active) {
        const auto& rule = *selected;
        std::vector<Entry> transient;
        const bool external = rule.intent_sector || rule.use_memoria;
        if (external) {
            if (rule.intent_sector) {
                const auto& binding = *rule.intent_sector;
                const auto file = simulacrum::memoria::sanitize_sector_name(binding.sector_id) + ".sqlite";
                const auto path = std::filesystem::path(profile.memoria_storage_dir) / "shards" / file;
                transient = provider({path.string(), binding.pack_id, binding.template_id});
            } else {
                transient = memoria(profile.memoria_storage_dir);
            }
            for (auto& entry : transient) {
                if (entry.id.empty() || entries_.count(entry.id) || !transient_ids.insert(entry.id).second)
                    throw std::invalid_argument("Provider entry requires a unique ID");
                entry.source = rule.source;
            }
        }
        std::vector<const Entry*> candidates;
        if (external) {
            for (const auto& entry : transient)
                if (!expired(entry, now)) candidates.push_back(&entry);
        } else {
            for (const auto& pair : entries_) {
                const auto& entry = pair.second;
                if (entry.source == rule.source && !expired(entry, now))
                    candidates.push_back(&entry);
            }
        }
        std::sort(candidates.begin(), candidates.end(), [](const Entry* a, const Entry* b) {
            if (a->priority != b->priority) return a->priority > b->priority;
            return a->id < b->id;
        });
        std::size_t count = 0;
        for (const auto* entry : candidates) {
            if (count >= rule.max_entries) break;
            if (entry->tokens > profile.token_budget - result.tokens) continue;
            result.entries.push_back(*entry);
            result.tokens += entry->tokens;
            ++count;
        }
    }
    return result;
}

} // namespace simulacrum::contextus
