#include "intent-injector/instruction_injector.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

namespace simulacrum::intent {

namespace {
void merge_unique(std::vector<std::string>& dst, const std::vector<std::string>& src) {
    for (const auto& s : src) {
        if (std::find(dst.begin(), dst.end(), s) == dst.end()) {
            dst.push_back(s);
        }
    }
}
} // namespace

InstructionInjector::InstructionInjector()
    : aliases_(std::make_shared<VariableAliasRegistry>()) {}

InstructionInjector::InstructionInjector(InjectionConfig config)
    : config_(std::move(config)),
      aliases_(std::make_shared<VariableAliasRegistry>()) {}

void InstructionInjector::set_aliases(VariableAliasRegistry::Ptr registry) {
    aliases_ = registry ? std::move(registry) : std::make_shared<VariableAliasRegistry>();
}

void InstructionInjector::register_alias(std::string name,
                                         std::string value,
                                         bool expand_nested,
                                         std::string description) {
    aliases_->register_alias(std::move(name), std::move(value), expand_nested, std::move(description));
}

void InstructionInjector::register_state_alias(std::string name,
                                               std::string state_key,
                                               std::string default_value,
                                               std::string description) {
    aliases_->register_state_alias(std::move(name), std::move(state_key),
                                   std::move(default_value), std::move(description));
}

void InstructionInjector::register_dynamic_alias(std::string name,
                                                 VariableAliasRegistry::DynamicProvider provider,
                                                 std::string default_value,
                                                 std::string description) {
    aliases_->register_dynamic_alias(std::move(name), std::move(provider),
                                     std::move(default_value), std::move(description));
}

void InstructionInjector::register_rule(InjectionRule rule) {
    if (rule.name.empty() || !rule.condition || !rule.instruction) return;
    auto it = std::find_if(rules_.begin(), rules_.end(),
                           [&](const InjectionRule& r) { return r.name == rule.name; });
    if (it != rules_.end()) *it = std::move(rule);
    else rules_.push_back(std::move(rule));
    sort_rules();
}

void InstructionInjector::register_template_rule(std::string name,
                                                 std::function<bool(const SystemState&)> condition,
                                                 std::string instruction_template,
                                                 int priority,
                                                 std::string group,
                                                 std::string open_tag,
                                                 std::string close_tag) {
    InjectionRule rule;
    rule.name        = std::move(name);
    rule.condition   = std::move(condition);
    rule.instruction = [tpl = std::move(instruction_template)](const SystemState&) { return tpl; };
    rule.priority    = priority;
    rule.group       = std::move(group);
    rule.open_tag    = std::move(open_tag);
    rule.close_tag   = std::move(close_tag);
    register_rule(std::move(rule));
}

void InstructionInjector::unregister_rule(const std::string& name) {
    rules_.erase(std::remove_if(rules_.begin(), rules_.end(),
                                [&](const InjectionRule& r) { return r.name == name; }),
                 rules_.end());
}

void InstructionInjector::clear_rules() { rules_.clear(); }

bool InstructionInjector::has_rule(const std::string& name) const {
    return std::any_of(rules_.begin(), rules_.end(),
                       [&](const InjectionRule& r) { return r.name == name; });
}

std::string InstructionInjector::resolve_template(const std::string& tpl,
                                                  const SystemState& state) const {
    if (!config_.expand_aliases || !aliases_) return tpl;
    return aliases_->resolve(tpl, state, config_.max_alias_depth);
}

std::string InstructionInjector::inject(const std::string& user_input,
                                        const SystemState& state) const {
    return inject_detailed(user_input, state).final_user_message;
}

InjectionResult InstructionInjector::inject_detailed(const std::string& user_input,
                                                     const SystemState& state) const {
    InjectionResult res;
    res.enabled = config_.enabled;
    res.final_user_message = user_input;
    if (!config_.enabled) return res;

    std::ostringstream po, so;
    size_t pt = 0, st = 0;
    int applied = 0;

    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (!rule.condition(state)) continue;

        std::string raw = rule.instruction(state);
        std::vector<std::string> rule_aliases;
        if (config_.expand_aliases && aliases_) {
            auto expanded = aliases_->resolve_detailed(raw, state, config_.max_alias_depth);
            raw = std::move(expanded.text);
            rule_aliases = std::move(expanded.resolved_aliases);
        }

        std::string wrapped = wrap(raw, rule);
        const size_t sep_len = (rule.group == "suffix")
            ? (st > 0 ? config_.separator.size() : 0)
            : (pt > 0 ? config_.separator.size() : 0);
        if (config_.max_instruction_chars > 0 &&
            pt + st + sep_len + wrapped.size() > config_.max_instruction_chars) {
            break;
        }

        if (rule.group == "suffix") {
            if (st > 0) so << config_.separator;
            so << wrapped;
            st += sep_len + wrapped.size();
        } else {
            if (pt > 0) po << config_.separator;
            po << wrapped;
            pt += sep_len + wrapped.size();
        }
        merge_unique(res.resolved_aliases, rule_aliases);
        res.applied_rules.push_back(rule.name);
        ++applied;
    }

    res.prefix_block = po.str();
    res.suffix_block = so.str();
    res.total_chars  = res.prefix_block.size() + res.suffix_block.size();
    res.final_user_message = apply_template(res.prefix_block, res.suffix_block,
                                            user_input, state, &res.resolved_aliases);
    return res;
}

std::string InstructionInjector::build_instructions(const SystemState& state) const {
    if (!config_.enabled) return "";
    std::ostringstream oss;
    size_t total = 0;
    int applied = 0;
    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (!rule.condition(state)) continue;

        std::string raw = rule.instruction(state);
        if (config_.expand_aliases && aliases_) {
            raw = aliases_->resolve(raw, state, config_.max_alias_depth);
        }

        std::string wrapped = wrap(raw, rule);
        const size_t sep_len = applied > 0 ? config_.separator.size() : 0;
        if (config_.max_instruction_chars > 0 &&
            total + sep_len + wrapped.size() > config_.max_instruction_chars) {
            break;
        }
        if (applied > 0) oss << config_.separator;
        oss << wrapped;
        total += sep_len + wrapped.size();
        ++applied;
    }
    return oss.str();
}

void InstructionInjector::sort_rules() {
    std::sort(rules_.begin(), rules_.end(),
              [](const InjectionRule& a, const InjectionRule& b) {
                  return a.priority > b.priority;
              });
}

std::string InstructionInjector::wrap(const std::string& raw, const InjectionRule& rule) const {
    const std::string& open  = rule.open_tag.empty()  ? config_.default_open_tag  : rule.open_tag;
    const std::string& close = rule.close_tag.empty() ? config_.default_close_tag : rule.close_tag;
    std::ostringstream oss;
    if (!open.empty()) oss << open << " ";
    oss << raw;
    if (!close.empty()) oss << " " << close;
    return oss.str();
}

std::string InstructionInjector::apply_template(const std::string& prefix,
                                                const std::string& suffix,
                                                const std::string& user_input,
                                                const SystemState& state,
                                                std::vector<std::string>* resolved_aliases_out) const {
    switch (config_.position) {
        case InjectionPosition::Prefix:
            if (prefix.empty()) return user_input;
            return prefix + config_.separator + config_.separator + user_input;
        case InjectionPosition::Suffix:
            if (suffix.empty()) return user_input;
            return user_input + config_.separator + config_.separator + suffix;
        case InjectionPosition::Wrap: {
            std::string r = user_input;
            if (!prefix.empty()) r = prefix + config_.separator + config_.separator + r;
            if (!suffix.empty()) r = r + config_.separator + config_.separator + suffix;
            return r;
        }
        case InjectionPosition::Replace: {
            std::string c;
            if (!prefix.empty()) c += prefix;
            if (!suffix.empty()) {
                if (!c.empty()) c += config_.separator;
                c += suffix;
            }
            return c.empty() ? user_input : c;
        }
        case InjectionPosition::Custom: {
            const std::string& tpl = config_.custom_template;
            std::string out;
            out.reserve(tpl.size() + prefix.size() + suffix.size() + user_input.size());

            auto flush_chunk = [&](std::string& chunk) {
                if (chunk.empty()) return;
                if (config_.expand_aliases && aliases_) {
                    auto expanded = aliases_->resolve_detailed(chunk, state, config_.max_alias_depth);
                    out += expanded.text;
                    if (resolved_aliases_out) {
                        merge_unique(*resolved_aliases_out, expanded.resolved_aliases);
                    }
                } else {
                    out += chunk;
                }
                chunk.clear();
            };

            std::string chunk;
            size_t i = 0;
            while (i < tpl.size()) {
                if (tpl[i] == '{') {
                    if (tpl.compare(i, 21, "{instructions_prefix}") == 0) {
                        flush_chunk(chunk);
                        out += prefix;
                        i += 21;
                        continue;
                    }
                    if (tpl.compare(i, 21, "{instructions_suffix}") == 0) {
                        flush_chunk(chunk);
                        out += suffix;
                        i += 21;
                        continue;
                    }
                    if (tpl.compare(i, 12, "{user_input}") == 0) {
                        flush_chunk(chunk);
                        out += user_input; // user_input tidak pernah di-expand alias
                        i += 12;
                        continue;
                    }
                }
                chunk.push_back(tpl[i]);
                ++i;
            }
            flush_chunk(chunk);
            return out;
        }
    }
    return user_input;
}

} // namespace simulacrum::intent