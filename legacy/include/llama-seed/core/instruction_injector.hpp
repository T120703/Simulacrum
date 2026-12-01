#pragma once
#include <string>
#include <vector>
#include <functional>
#include <unordered_map>
#include <memory>

namespace llamaseed {

enum class InjectionPosition { Prefix, Suffix, Wrap, Replace, Custom };

inline const char* injection_position_name(InjectionPosition p) {
    switch (p) {
        case InjectionPosition::Prefix: return "prefix";
        case InjectionPosition::Suffix: return "suffix";
        case InjectionPosition::Wrap: return "wrap";
        case InjectionPosition::Replace: return "replace";
        case InjectionPosition::Custom: return "custom";
    }
    return "unknown";
}

struct InjectionState {
    std::unordered_map<std::string, std::string> data;
    void set(const std::string& key, const char* value) { 
        data[key] = value ? value : ""; 
    }
    void set(const std::string& key, const std::string& value) { data[key]=value; }
    void set(const std::string& key, int value) { data[key]=std::to_string(value); }
    void set(const std::string& key, float value) { data[key]=std::to_string(value); }
    void set(const std::string& key, bool value) { data[key]=value?"true":"false"; }
    std::string get_string(const std::string& key, const std::string& default_val="") const { auto it=data.find(key); return it!=data.end()?it->second:default_val; }
    int get_int(const std::string& key, int default_val=0) const { auto it=data.find(key); if(it==data.end()) return default_val; try{return std::stoi(it->second);}catch(...){return default_val;} }
    float get_float(const std::string& key, float default_val=0.0f) const { auto it=data.find(key); if(it==data.end()) return default_val; try{return std::stof(it->second);}catch(...){return default_val;} }
    bool get_bool(const std::string& key, bool default_val=false) const { auto it=data.find(key); if(it==data.end()) return default_val; return it->second=="true"||it->second=="1"; }
    bool has(const std::string& key) const { return data.find(key)!=data.end(); }
};

struct InjectionRule {
    std::string name;
    std::function<bool(const InjectionState&)> condition;
    std::function<std::string(const InjectionState&)> instruction;
    int priority = 0;
    std::string group = "prefix";
    std::string open_tag = "[INSTRUKSI]";
    std::string close_tag = "";
};

struct InjectionConfig {
    bool enabled = true;
    InjectionPosition position = InjectionPosition::Prefix;
    size_t max_instruction_chars = 500;
    int max_active_rules = 4;
    std::string separator = "\n";
    std::string custom_template;
    std::string default_open_tag = "[INSTRUKSI]";
    std::string default_close_tag = "";
};

struct InjectionResult {
    std::string final_user_message;
    std::vector<std::string> applied_rules;
    std::string prefix_block;
    std::string suffix_block;
    size_t total_chars = 0;
    bool enabled = false;
};

class InstructionInjector {
public:
    InstructionInjector();
    explicit InstructionInjector(InjectionConfig config);
    void set_config(const InjectionConfig& cfg) { config_=cfg; }
    const InjectionConfig& config() const { return config_; }
    void set_enabled(bool v) { config_.enabled=v; }
    bool is_enabled() const { return config_.enabled; }
    void register_rule(InjectionRule rule);
    void unregister_rule(const std::string& name);
    void clear_rules();
    size_t rule_count() const { return rules_.size(); }
    std::vector<std::string> list_rules() const;
    bool has_rule(const std::string& name) const;
    std::string inject(const std::string& user_input, const InjectionState& state) const;
    InjectionResult inject_detailed(const std::string& user_input, const InjectionState& state) const;
    std::string build_instructions(const InjectionState& state) const;
    bool save_config(const std::string& path) const;
    bool load_config(const std::string& path);
private:
    InjectionConfig config_;
    std::vector<InjectionRule> rules_;
    void sort_rules_by_priority();
    std::string wrap_instruction(const std::string& raw, const InjectionRule& rule) const;
    std::string apply_template(const std::string& prefix_block, const std::string& suffix_block, const std::string& user_input) const;
};

} // namespace llamaseed