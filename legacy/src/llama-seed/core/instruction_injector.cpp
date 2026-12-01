#include "llama-seed/core/instruction_injector.hpp"
#include <algorithm>
#include <sstream>
#include <fstream>

namespace llamaseed {

InstructionInjector::InstructionInjector() {}
InstructionInjector::InstructionInjector(InjectionConfig config) : config_(std::move(config)) {}

void InstructionInjector::register_rule(InjectionRule rule) {
    if (rule.name.empty() || !rule.condition || !rule.instruction) return;
    auto it = std::find_if(rules_.begin(), rules_.end(), [&](const InjectionRule& r){ return r.name==rule.name; });
    if (it!=rules_.end()) *it=std::move(rule); else rules_.push_back(std::move(rule));
    sort_rules_by_priority();
}

void InstructionInjector::unregister_rule(const std::string& name) {
    rules_.erase(std::remove_if(rules_.begin(), rules_.end(), [&](const InjectionRule& r){ return r.name==name; }), rules_.end());
}

void InstructionInjector::clear_rules() { rules_.clear(); }

std::vector<std::string> InstructionInjector::list_rules() const {
    std::vector<std::string> out; out.reserve(rules_.size());
    for (const auto& r : rules_) out.push_back(r.name);
    return out;
}

bool InstructionInjector::has_rule(const std::string& name) const {
    return std::any_of(rules_.begin(), rules_.end(), [&](const InjectionRule& r){ return r.name==name; });
}

std::string InstructionInjector::inject(const std::string& user_input, const InjectionState& state) const {
    if (!config_.enabled || rules_.empty()) return user_input;
    std::ostringstream po, so; size_t pt=0, st=0; int applied=0;
    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (pt+st >= config_.max_instruction_chars) break;
        if (rule.condition(state)) {
            std::string wrapped = wrap_instruction(rule.instruction(state), rule);
            if (rule.group=="suffix") { if(st>0) so<<config_.separator; so<<wrapped; st+=wrapped.size(); }
            else { if(pt>0) po<<config_.separator; po<<wrapped; pt+=wrapped.size(); }
            applied++;
        }
    }
    return apply_template(po.str(), so.str(), user_input);
}

InjectionResult InstructionInjector::inject_detailed(const std::string& user_input, const InjectionState& state) const {
    InjectionResult res; res.enabled=config_.enabled;
    if (!config_.enabled || rules_.empty()) { res.final_user_message=user_input; return res; }
    std::ostringstream po, so; size_t pt=0, st=0; int applied=0;
    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (pt+st >= config_.max_instruction_chars) break;
        if (rule.condition(state)) {
            std::string wrapped = wrap_instruction(rule.instruction(state), rule);
            if (rule.group=="suffix") { if(st>0) so<<config_.separator; so<<wrapped; st+=wrapped.size(); }
            else { if(pt>0) po<<config_.separator; po<<wrapped; pt+=wrapped.size(); }
            res.applied_rules.push_back(rule.name); applied++;
        }
    }
    res.prefix_block=po.str(); res.suffix_block=so.str(); res.total_chars=pt+st;
    res.final_user_message=apply_template(res.prefix_block, res.suffix_block, user_input);
    return res;
}

std::string InstructionInjector::build_instructions(const InjectionState& state) const {
    if (!config_.enabled) return "";
    std::ostringstream oss; size_t total=0; int applied=0;
    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (total >= config_.max_instruction_chars) break;
        if (rule.condition(state)) {
            std::string wrapped = wrap_instruction(rule.instruction(state), rule);
            if (total+wrapped.size() > config_.max_instruction_chars) break;
            if (applied>0) oss<<config_.separator;
            oss<<wrapped; total+=wrapped.size(); applied++;
        }
    }
    return oss.str();
}

bool InstructionInjector::save_config(const std::string& path) const {
    std::ofstream out(path); if(!out) return false;
    out << "{\n";
    out << "  \"enabled\": " << (config_.enabled?"true":"false") << ",\n";
    out << "  \"position\": \"" << injection_position_name(config_.position) << "\",\n";
    out << "  \"max_instruction_chars\": " << config_.max_instruction_chars << ",\n";
    out << "  \"max_active_rules\": " << config_.max_active_rules << ",\n";
    out << "  \"separator\": \"" << config_.separator << "\",\n";
    out << "  \"default_open_tag\": \"" << config_.default_open_tag << "\",\n";
    out << "  \"default_close_tag\": \"" << config_.default_close_tag << "\"\n";
    out << "}\n";
    return true;
}

bool InstructionInjector::load_config(const std::string& path) {
    std::ifstream in(path); if(!in) return false;
    std::string line;
    while (std::getline(in,line)) {
        if (line.find("\"enabled\"") != std::string::npos) config_.enabled = line.find("true")!=std::string::npos;
        else if (line.find("\"max_instruction_chars\"") != std::string::npos) {
            size_t pos=line.find(":"); if(pos!=std::string::npos) config_.max_instruction_chars=std::stoul(line.substr(pos+1));
        } else if (line.find("\"max_active_rules\"") != std::string::npos) {
            size_t pos=line.find(":"); if(pos!=std::string::npos) config_.max_active_rules=std::stoi(line.substr(pos+1));
        }
    }
    return true;
}

void InstructionInjector::sort_rules_by_priority() {
    std::sort(rules_.begin(), rules_.end(), [](const InjectionRule& a, const InjectionRule& b){ return a.priority > b.priority; });
}

std::string InstructionInjector::wrap_instruction(const std::string& raw, const InjectionRule& rule) const {
    std::string open = rule.open_tag.empty() ? config_.default_open_tag : rule.open_tag;
    std::string close = rule.close_tag.empty() ? config_.default_close_tag : rule.close_tag;
    std::ostringstream oss;
    if (!open.empty()) oss << open << " ";
    oss << raw;
    if (!close.empty()) oss << " " << close;
    return oss.str();
}

std::string InstructionInjector::apply_template(const std::string& prefix_block, const std::string& suffix_block, const std::string& user_input) const {
    switch (config_.position) {
        case InjectionPosition::Prefix:
            if (prefix_block.empty()) return user_input;
            return prefix_block + config_.separator + config_.separator + user_input;
        case InjectionPosition::Suffix:
            if (suffix_block.empty()) return user_input;
            return user_input + config_.separator + config_.separator + suffix_block;
        case InjectionPosition::Wrap: {
            std::string r = user_input;
            if (!prefix_block.empty()) r = prefix_block + config_.separator + config_.separator + r;
            if (!suffix_block.empty()) r = r + config_.separator + config_.separator + suffix_block;
            return r;
        }
        case InjectionPosition::Replace: {
            std::string c;
            if (!prefix_block.empty()) c += prefix_block;
            if (!suffix_block.empty()) { if(!c.empty()) c+=config_.separator; c+=suffix_block; }
            return c.empty() ? user_input : c;
        }
        case InjectionPosition::Custom: {
            std::string r = config_.custom_template;
            auto repl = [&](std::string& s, const std::string& from, const std::string& to){ size_t pos=0; while((pos=s.find(from,pos))!=std::string::npos){s.replace(pos,from.length(),to);pos+=to.length();} };
            repl(r,"{instructions_prefix}",prefix_block);
            repl(r,"{instructions_suffix}",suffix_block);
            repl(r,"{user_input}",user_input);
            return r;
        }
    }
    return user_input;
}

} // namespace llamaseed