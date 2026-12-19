#include "memoria/pinned_cache/pinned_sector_cache.hpp"
#include "memoria/common/math_utils.hpp"
#include "memoria/locked_memory/locked_buffer.hpp"

#include <algorithm>
#include <mutex>
#include <set>
#include <tuple>

namespace simulacrum::memoria {
namespace {
void wipe_json(Json& value) noexcept {
    try {
        if (value.is_string()) {
            auto& s = value.get_ref<std::string&>();
            mem::secure_zero(s.data(), s.size());
        } else if (value.is_array()) {
            for (auto& item : value) wipe_json(item);
        } else if (value.is_object()) {
            for (auto it = value.begin(); it != value.end(); ++it) wipe_json(it.value());
        }
    } catch (...) {}
}
void wipe_record(MemoryRecord& record) noexcept {
    wipe_json(record.metadata);
    wipe_json(record.llm_content);
    auto wipe = [](std::string& s) { mem::secure_zero(s.data(), s.size()); };
    wipe(record.system.memory_id); wipe(record.system.template_id); wipe(record.system.sector_id);
    wipe(record.system.lifecycle_status);
}
void wipe_entry(PinnedEntry& entry) noexcept {
    wipe_record(entry.record);
    mem::secure_zero(entry.rendered_compact.data(), entry.rendered_compact.size());
    mem::secure_zero(entry.rendered_full.data(), entry.rendered_full.size());
    mem::secure_zero(entry.slot_header.data(), entry.slot_header.size());
    mem::secure_zero(entry.prompt_slot.data(), entry.prompt_slot.size());
    mem::secure_zero(entry.gov.sector_id.data(), entry.gov.sector_id.size());
    mem::secure_zero(entry.gov.topic_id.data(), entry.gov.topic_id.size());
    mem::secure_zero(entry.gov.lookup_key.data(), entry.gov.lookup_key.size());
    for (auto& tag : entry.gov.tags) mem::secure_zero(tag.data(), tag.size());
    for (auto& key : entry.gov.trigger_keys) mem::secure_zero(key.data(), key.size());
}
bool has_string(const std::vector<std::string>& values, const std::string& target) {
    return std::find(values.begin(), values.end(), target) != values.end();
}
int effect_rank(PolicyEffect effect) noexcept {
    return effect == PolicyEffect::Block ? 0 : effect == PolicyEffect::Require ? 1 : 2;
}
} // namespace

PinnedSectorCache::PinnedSectorCache(PinnedCacheConfig cfg) : config_(cfg) {}

void PinnedSectorCache::configure(PinnedCacheConfig cfg) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    config_ = cfg;
    while (true) {
        size_t used = 0;
        for (const auto& item : by_id_) used = sat_add(used, item.second.estimated_ram_bytes);
        if (used <= config_.global_ram_budget_bytes || by_id_.empty()) break;
        auto victim = std::min_element(by_id_.begin(), by_id_.end(), [](const auto& a, const auto& b) {
            return std::tie(a.second.gov.priority, a.first) < std::tie(b.second.gov.priority, b.first);
        });
        const auto id = victim->first;
        erase_locked(id);
    }
    for (const auto& budget : sector_budgets_) {
        while (true) {
            size_t used = 0;
            for (const auto& id : by_sector_[budget.first]) used = sat_add(used, by_id_.at(id).estimated_ram_bytes);
            if (used <= budget.second || by_sector_[budget.first].empty()) break;
            auto victim = by_sector_[budget.first].begin();
            for (auto it = by_sector_[budget.first].begin(); it != by_sector_[budget.first].end(); ++it) {
                const auto& a = by_id_.at(*it);
                const auto& b = by_id_.at(*victim);
                if (std::tie(a.gov.priority, *it) < std::tie(b.gov.priority, *victim)) victim = it;
            }
            const auto id = *victim;
            erase_locked(id);
        }
    }
}

void PinnedSectorCache::set_sector_budget(const std::string& sector, size_t bytes) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (bytes == 0) sector_budgets_.erase(sector);
    else sector_budgets_[sector] = bytes;
    const size_t limit = sector_budgets_.count(sector) ? sector_budgets_[sector] :
        (schema_sector_budgets_.count(sector) ? schema_sector_budgets_[sector] : 0);
    if (!limit) return;
    while (by_sector_.count(sector)) {
        size_t used = 0;
        for (const auto& id : by_sector_[sector]) used = sat_add(used, by_id_.at(id).estimated_ram_bytes);
        if (used <= limit || by_sector_[sector].empty()) break;
        auto victim = by_sector_[sector].begin();
        for (auto it = by_sector_[sector].begin(); it != by_sector_[sector].end(); ++it) {
            const auto& a = by_id_.at(*it);
            const auto& b = by_id_.at(*victim);
            if (std::tie(a.gov.priority, *it) < std::tie(b.gov.priority, *victim)) victim = it;
        }
        const auto id = *victim;
        erase_locked(id);
    }
}

void PinnedSectorCache::erase_locked(const std::string& id) {
    auto found = by_id_.find(id);
    if (found == by_id_.end()) return;
    auto& entry = found->second;
    auto erase_index = [&](auto& index, const std::string& key) {
        if (key.empty()) return;
        auto it = index.find(key);
        if (it == index.end()) return;
        it->second.erase(id);
        if (it->second.empty()) index.erase(it);
    };
    erase_index(by_sector_, entry.gov.sector_id);
    if (entry.gov.activation == ActivationMode::Always) erase_index(by_slot_always_, entry.prompt_slot);
    erase_index(by_lookup_key_, entry.gov.lookup_key);
    for (const auto& key : entry.gov.trigger_keys) erase_index(by_trigger_key_, key);
    wipe_entry(entry);
    by_id_.erase(found);
}

void PinnedSectorCache::clear() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    while (!by_id_.empty()) erase_locked(by_id_.begin()->first);
    by_sector_.clear(); by_slot_always_.clear(); by_lookup_key_.clear(); by_trigger_key_.clear();
    schema_sector_budgets_.clear();
}

size_t PinnedSectorCache::sector_budget_locked(const std::string& sector) const {
    const auto explicit_budget = sector_budgets_.find(sector);
    if (explicit_budget != sector_budgets_.end()) return explicit_budget->second;
    const auto schema_budget = schema_sector_budgets_.find(sector);
    return schema_budget == schema_sector_budgets_.end() ? 0 : schema_budget->second;
}

Result<bool> PinnedSectorCache::upsert(const MemoryRecord& record, const SchemaRegistry& schema) {
    if (record.system.memory_id.empty())
        return Result<bool>::error(MemoriaStatus::ErrorValidationFailed, "pinned entry requires a memory_id");
    const auto* tpl = schema.find_template(record.system.template_id);
    if (!tpl || tpl->is_abstract)
        return Result<bool>::error(MemoriaStatus::ErrorTemplateNotFound, "pinned entry template is unavailable");
    const auto* sector = schema.find_sector(record.system.sector_id.empty() ? tpl->policy.sector_id : record.system.sector_id);
    if (!sector)
        return Result<bool>::error(MemoriaStatus::ErrorSectorNotFound, "pinned entry sector is unavailable");

    PinnedEntry entry;
    entry.record = record;
    if (entry.record.system.sector_id.empty()) entry.record.system.sector_id = sector->sector_id;
    entry.gov = schema.project_governance(record.system.template_id, entry.record);
    entry.prompt_slot = sector->prompt_slot;
    entry.slot_order = sector->slot_order;
    entry.slot_header = sector->slot_header;
    if (entry.gov.inject_to_llm) {
        entry.rendered_compact = schema.render_record(entry.record, RenderMode::Compact);
        entry.rendered_full = schema.render_record(entry.record, RenderMode::Full);
    }
    entry.compact_tokens = estimate_tokens(entry.rendered_compact);
    entry.full_tokens = estimate_tokens(entry.rendered_full);
    std::string meta = entry.record.metadata.dump();
    std::string content = entry.record.llm_content.dump();
    size_t bytes = sizeof(PinnedEntry);
    bytes = sat_add(bytes, entry.record.system.memory_id.size());
    bytes = sat_add(bytes, entry.record.system.template_id.size());
    bytes = sat_add(bytes, entry.record.system.sector_id.size());
    bytes = sat_add(bytes, meta.size()); bytes = sat_add(bytes, content.size());
    bytes = sat_add(bytes, entry.gov.lookup_key.size());
    bytes = sat_add(bytes, entry.rendered_compact.size()); bytes = sat_add(bytes, entry.rendered_full.size());
    bytes = sat_add(bytes, entry.slot_header.size());
    for (const auto& tag : entry.gov.tags) bytes = sat_add(bytes, tag.size());
    for (const auto& key : entry.gov.trigger_keys) bytes = sat_add(bytes, key.size());
    entry.estimated_ram_bytes = bytes;
    mem::secure_zero(meta.data(), meta.size());
    mem::secure_zero(content.data(), content.size());

    std::unique_lock<std::shared_mutex> lock(mutex_);
    schema_sector_budgets_[sector->sector_id] = sector->ram_budget_bytes;
    const auto existing = by_id_.find(entry.record.system.memory_id);
    const size_t old_bytes = existing == by_id_.end() ? 0 : existing->second.estimated_ram_bytes;
    size_t used_global = 0;
    for (const auto& item : by_id_) used_global = sat_add(used_global, item.second.estimated_ram_bytes);
    size_t used_sector = 0;
    const auto sector_it = by_sector_.find(entry.gov.sector_id);
    if (sector_it != by_sector_.end()) for (const auto& id : sector_it->second) {
        if (id != entry.record.system.memory_id) used_sector = sat_add(used_sector, by_id_.at(id).estimated_ram_bytes);
    }
    const size_t global_without_old = used_global >= old_bytes ? used_global - old_bytes : 0;
    const size_t next_global = sat_add(global_without_old, entry.estimated_ram_bytes);
    const size_t sector_limit = sector_budget_locked(entry.gov.sector_id);
    const size_t next_sector = sat_add(used_sector, entry.estimated_ram_bytes);
    if (next_global > config_.global_ram_budget_bytes || (sector_limit && next_sector > sector_limit)) {
        if (config_.overflow_policy == PinnedOverflowPolicy::Reject) {
            wipe_entry(entry);
            return Result<bool>::error(MemoriaStatus::ErrorPinnedBudgetExceeded, "pinned RAM budget exceeded");
        }
        erase_locked(entry.record.system.memory_id);
        wipe_entry(entry);
        return {false, MemoriaStatus::Success, {}};
    }
    erase_locked(entry.record.system.memory_id);
    const std::string id = entry.record.system.memory_id;
    by_id_.emplace(id, std::move(entry));
    const auto& stored = by_id_.at(id);
    by_sector_[stored.gov.sector_id].insert(id);
    if (stored.gov.activation == ActivationMode::Always) by_slot_always_[stored.prompt_slot].insert(id);
    if (!stored.gov.lookup_key.empty()) by_lookup_key_[stored.gov.lookup_key].insert(id);
    for (const auto& key : stored.gov.trigger_keys) if (!key.empty()) by_trigger_key_[key].insert(id);
    return {true, MemoriaStatus::Success, {}};
}

bool PinnedSectorCache::remove(const std::string& id) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!by_id_.count(id)) return false;
    erase_locked(id);
    return true;
}

void PinnedSectorCache::remove_sector(const std::string& sector) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto it = by_sector_.find(sector);
    if (it == by_sector_.end()) return;
    const std::vector<std::string> ids(it->second.begin(), it->second.end());
    for (const auto& id : ids) erase_locked(id);
}

std::optional<PinnedEntry> PinnedSectorCache::get(const std::string& id) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? std::nullopt : std::optional<PinnedEntry>(it->second);
}
bool PinnedSectorCache::contains(const std::string& id) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return by_id_.count(id) != 0;
}

bool PinnedSectorCache::topic_matches(const PinnedEntry& entry, const std::string& topic) {
    return topic.empty() || entry.gov.scope == "global" || entry.gov.topic_id.empty() || entry.gov.topic_id == topic;
}
bool PinnedSectorCache::tags_match(const PinnedEntry& entry, const std::vector<std::string>& tags) {
    if (entry.gov.tags.empty() || tags.empty()) return true;
    for (const auto& tag : entry.gov.tags) if (has_string(tags, tag)) return true;
    return false;
}

std::vector<PinnedEntry> PinnedSectorCache::list_sector(const std::string& sector,
                                                        const SectorFilter& filter) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<PinnedEntry> result;
    const auto it = by_sector_.find(sector);
    if (it == by_sector_.end()) return result;
    for (const auto& id : it->second) {
        const auto& entry = by_id_.at(id);
        if (!topic_matches(entry, filter.topic_id) || !tags_match(entry, filter.required_tags)) continue;
        if (filter.activation && entry.gov.activation != *filter.activation) continue;
        if (filter.effect && entry.gov.effect != *filter.effect) continue;
        result.push_back(entry);
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.gov.priority != b.gov.priority) return a.gov.priority > b.gov.priority;
        return a.record.system.memory_id < b.record.system.memory_id;
    });
    return result;
}

std::optional<PinnedEntry> PinnedSectorCache::get_by_key(const std::string& key,
                                                          const std::string& sector,
                                                          const std::string& topic) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const auto it = by_lookup_key_.find(key);
    if (it == by_lookup_key_.end()) return std::nullopt;
    const PinnedEntry* best = nullptr;
    for (const auto& id : it->second) {
        const auto& entry = by_id_.at(id);
        if (!sector.empty() && entry.gov.sector_id != sector) continue;
        if (!topic_matches(entry, topic)) continue;
        if (!best || (entry.gov.topic_id == topic && best->gov.topic_id != topic) ||
            (entry.gov.topic_id == best->gov.topic_id && entry.gov.priority > best->gov.priority) ||
            (entry.gov.topic_id == best->gov.topic_id && entry.gov.priority == best->gov.priority && id < best->record.system.memory_id)) best = &entry;
    }
    return best ? std::optional<PinnedEntry>(*best) : std::nullopt;
}

TriggerMatchResult PinnedSectorCache::match_triggers(const std::vector<std::string>& keys,
                                                      const TriggerFilter& filter) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    TriggerMatchResult result;
    IdSet matched;
    for (const auto& key : keys) {
        const auto posting = by_trigger_key_.find(key);
        if (posting == by_trigger_key_.end()) continue;
        matched.insert(posting->second.begin(), posting->second.end());
    }
    for (const auto& id : matched) {
        const auto& entry = by_id_.at(id);
        if (!topic_matches(entry, filter.topic_id) || !tags_match(entry, filter.context_tags)) continue;
        if (!filter.sectors.empty() && !has_string(filter.sectors, entry.gov.sector_id)) continue;
        result.all_matches.push_back(entry);
    }
    std::sort(result.all_matches.begin(), result.all_matches.end(), [](const auto& a, const auto& b) {
        const int ar = effect_rank(a.gov.effect), br = effect_rank(b.gov.effect);
        if (ar != br) return ar < br;
        if (a.gov.priority != b.gov.priority) return a.gov.priority > b.gov.priority;
        return a.record.system.memory_id < b.record.system.memory_id;
    });
    for (const auto& entry : result.all_matches) {
        switch (entry.gov.effect) {
            case PolicyEffect::Block: result.blocked = true; result.blocking_entries.push_back(entry); break;
            case PolicyEffect::Require: result.required_entries.push_back(entry); break;
            case PolicyEffect::Inform: result.inform_entries.push_back(entry); break;
        }
    }
    return result;
}

PinnedContextBundle PinnedSectorCache::assemble_pinned_context(const PinnedContextRequest& request) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    PinnedContextBundle bundle;
    IdSet selected;
    auto accept = [&](const PinnedEntry& entry) {
        if (!entry.gov.inject_to_llm || !topic_matches(entry, request.topic_id) || !tags_match(entry, request.context_tags)) return;
        if (!request.include_slots.empty() && !has_string(request.include_slots, entry.prompt_slot)) return;
        selected.insert(entry.record.system.memory_id);
    };
    for (const auto& [slot, ids] : by_slot_always_) {
        (void)slot;
        for (const auto& id : ids) accept(by_id_.at(id));
    }
    if (!request.trigger_keys.empty()) {
        IdSet trigger_ids;
        for (const auto& key : request.trigger_keys) {
            const auto posting = by_trigger_key_.find(key);
            if (posting != by_trigger_key_.end()) trigger_ids.insert(posting->second.begin(), posting->second.end());
        }
        for (const auto& id : trigger_ids) accept(by_id_.at(id));
    }
    std::vector<const PinnedEntry*> entries;
    entries.reserve(selected.size());
    for (const auto& id : selected) entries.push_back(&by_id_.at(id));
    std::sort(entries.begin(), entries.end(), [](const auto* a, const auto* b) {
        if (a->slot_order != b->slot_order) return a->slot_order < b->slot_order;
        if (a->prompt_slot != b->prompt_slot) return a->prompt_slot < b->prompt_slot;
        const int ar = effect_rank(a->gov.effect), br = effect_rank(b->gov.effect);
        if (ar != br) return ar < br;
        if (a->gov.priority != b->gov.priority) return a->gov.priority > b->gov.priority;
        return a->record.system.memory_id < b->record.system.memory_id;
    });
    bool full = request.preferred_mode == RenderMode::Full;
    if (full) {
        size_t full_cost = 0;
        std::string previous_slot;
        for (const auto* entry : entries) {
            if (entry->prompt_slot != previous_slot) full_cost = sat_add(full_cost, estimate_tokens(entry->slot_header));
            full_cost = sat_add(full_cost, entry->full_tokens);
            previous_slot = entry->prompt_slot;
        }
        if (full_cost > request.max_tokens) full = false;
    }
    std::string previous_slot;
    for (const auto* entry : entries) {
        const std::string& line = full ? entry->rendered_full : entry->rendered_compact;
        const size_t header_cost = entry->prompt_slot == previous_slot ? 0 : estimate_tokens(entry->slot_header);
        const size_t cost = sat_add(header_cost, full ? entry->full_tokens : entry->compact_tokens);
        if (sat_add(bundle.total_tokens, cost) > request.max_tokens) {
            ++bundle.omitted_count;
            continue;
        }
        auto section = std::find_if(bundle.sections.begin(), bundle.sections.end(), [&](const auto& s) {
            return s.prompt_slot == entry->prompt_slot;
        });
        if (section == bundle.sections.end()) {
            bundle.sections.push_back({entry->prompt_slot, entry->slot_order, entry->slot_header, {}, {}, 0});
            section = std::prev(bundle.sections.end());
        }
        section->memory_ids.push_back(entry->record.system.memory_id);
        section->lines.push_back(line);
        section->tokens_used = sat_add(section->tokens_used, cost);
        if (!entry->slot_header.empty() && header_cost) {
            if (!bundle.assembled_text.empty()) bundle.assembled_text.push_back('\n');
            bundle.assembled_text += entry->slot_header;
        }
        if (!line.empty()) {
            if (!bundle.assembled_text.empty()) bundle.assembled_text.push_back('\n');
            bundle.assembled_text += line;
        }
        bundle.total_tokens = sat_add(bundle.total_tokens, cost);
        previous_slot = entry->prompt_slot;
    }
    return bundle;
}

PinnedCacheStats PinnedSectorCache::stats() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    PinnedCacheStats result;
    result.entry_count = by_id_.size();
    result.global_ram_budget_bytes = config_.global_ram_budget_bytes;
    for (const auto& item : by_id_) {
        const auto& sector = item.second.gov.sector_id;
        result.total_ram_bytes = sat_add(result.total_ram_bytes, item.second.estimated_ram_bytes);
        result.ram_by_sector[sector] = sat_add(result.ram_by_sector[sector], item.second.estimated_ram_bytes);
        result.count_by_sector[sector] = sat_add(result.count_by_sector[sector], size_t{1});
    }
    for (const auto& item : result.count_by_sector) result.active_sectors.push_back(item.first);
    std::sort(result.active_sectors.begin(), result.active_sectors.end());
    return result;
}

size_t PinnedSectorCache::estimate_tokens(const std::string& text) noexcept {
    return text.empty() ? 0 : (text.size() + 3) / 4;
}

} // namespace simulacrum::memoria
