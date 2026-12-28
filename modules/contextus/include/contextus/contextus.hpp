#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::contextus {

// Time is supplied by the caller in a consistent unit (e.g. Unix seconds).
using Time = std::int64_t;

struct Entry {
    std::string id;
    std::string source;
    std::string content;
    std::size_t tokens = 0; // Caller-provided cost, including any formatting overhead.
    int priority = 0;
    std::optional<Time> expires_at;
};

struct IntentSector {
    std::string db_path;
    std::string pack_id;
    std::string template_id;
};

// The caller binds the active input and recognizer to this per-request provider.
using IntentProvider = std::function<std::vector<Entry>(const IntentSector&)>;

using MemoriaProvider = std::function<std::vector<Entry>(const std::string& storage_dir)>;

// Both is a profile setting only. Each assembly runs one concrete phase.
enum class Phase { Input, AfterOutput, Both };

struct IntentBinding {
    std::string pack_id;
    std::string template_id;
    std::string sector_id = "intent";
};

struct SourceRule {
    std::string source;
    std::size_t max_entries = 0;
    std::optional<IntentBinding> intent_sector = std::nullopt;
    bool use_memoria = false;
};

enum class IntentStrategy { Native, Discretio };

struct IntentPipelineConfig {
    IntentStrategy strategy = IntentStrategy::Native;
    std::string model_path;
    std::string negative_template;
};

struct Profile {
    std::string name;
    std::size_t token_budget = 0;
    // Order defines source precedence. Sources without a rule are excluded.
    std::vector<SourceRule> sources;
    std::string memoria_storage_dir = {};
    bool intent_enabled = true;
    Phase intent_phase = Phase::Input;
    Phase memoria_phase = Phase::Input;
    bool memoria_enabled = true;
    IntentPipelineConfig pipeline{};
};

struct Assembly {
    std::string profile;
    std::vector<Entry> entries;
    std::size_t tokens = 0;
};

class Contextus {
public:
    // IDs are unique across sources. Replaces an existing entry with the same ID.
    void upsert(Entry entry);
    bool erase(const std::string& id);
    std::size_t prune(Time now);
    std::vector<Entry> snapshot() const;

    // Selection is read-only. Within each source, higher priority wins,
    // with ID as a deterministic tie breaker.
    Assembly assemble(const Profile& profile, Time now) const;

    Assembly assemble(const Profile& profile, Time now, const IntentProvider& provider) const;

    Assembly assemble(const Profile& profile, Time now, const IntentProvider& provider,
                      const MemoriaProvider& memoria) const;

    Assembly assemble_at(Phase phase, const Profile& profile, Time now,
                         const IntentProvider& provider = {},
                         const MemoriaProvider& memoria = {}) const;

private:
    std::map<std::string, Entry> entries_;
};

} // namespace simulacrum::contextus
