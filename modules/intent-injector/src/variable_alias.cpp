#include "intent-injector/variable_alias.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

using json = nlohmann::json;

namespace {

bool is_valid_placeholder_name(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isalnum(c) && c != '_' && c != '.' && c != '-') {
            return false;
        }
    }
    return true;
}

void push_unique(std::vector<std::string>& vec, const std::string& item) {
    if (std::find(vec.begin(), vec.end(), item) == vec.end()) {
        vec.push_back(item);
    }
}

std::string json_scalar_to_string(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number() || v.is_boolean()) return v.dump();
    throw std::runtime_error("nilai alias/default harus string, number, atau boolean");
}

std::string json_text_or_lines(const json& v, const std::string& ctx) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_array()) {
        std::ostringstream oss;
        for (size_t i = 0; i < v.size(); ++i) {
            if (!v[i].is_string()) {
                throw std::runtime_error(ctx + ": elemen array teks harus string");
            }
            if (i > 0) oss << '\n';
            oss << v[i].get<std::string>();
        }
        return oss.str();
    }
    throw std::runtime_error(ctx + ": nilai teks harus string atau array of string");
}

} // namespace

void VariableAliasRegistry::register_alias(std::string name,
                                           std::string value,
                                           bool expand_nested,
                                           std::string description) {
    AliasDefinition def;
    def.kind          = AliasKind::Static;
    def.name          = std::move(name);
    def.value         = std::move(value);
    def.expand_nested = expand_nested;
    def.description   = std::move(description);
    register_definition(std::move(def));
}

void VariableAliasRegistry::register_state_alias(std::string name,
                                                 std::string state_key,
                                                 std::string default_value,
                                                 std::string description) {
    AliasDefinition def;
    def.kind          = AliasKind::State;
    def.name          = std::move(name);
    def.value         = std::move(state_key);
    def.default_value = std::move(default_value);
    def.expand_nested = false;
    def.description   = std::move(description);
    register_definition(std::move(def));
}

void VariableAliasRegistry::register_dynamic_alias(std::string name,
                                                   DynamicProvider provider,
                                                   std::string default_value,
                                                   std::string description) {
    if (!provider) return;
    AliasDefinition def;
    def.kind          = AliasKind::Dynamic;
    def.name          = std::move(name);
    def.default_value = std::move(default_value);
    def.expand_nested = false;
    def.description   = std::move(description);
    def.provider      = std::move(provider);
    register_definition(std::move(def));
}

void VariableAliasRegistry::register_definition(AliasDefinition def) {
    if (!is_valid_placeholder_name(def.name)) {
        throw std::invalid_argument("nama alias tidak valid: '" + def.name +
                                    "' (hanya izinkan [A-Za-z0-9_.-])");
    }
    if (def.name.rfind("state.", 0) == 0) {
        throw std::invalid_argument("nama alias tidak boleh diawali 'state.': '" + def.name + "'");
    }
    if (def.kind == AliasKind::State && def.value.empty()) {
        throw std::invalid_argument("state alias '" + def.name + "' wajib punya state_key");
    }
    if (def.kind == AliasKind::Dynamic && !def.provider) {
        throw std::invalid_argument("dynamic alias '" + def.name + "' wajib punya provider");
    }
    std::unique_lock<std::shared_mutex> lock(rw_mutex_);
    aliases_[def.name] = std::move(def);
}

void VariableAliasRegistry::unregister_alias(const std::string& name) {
    std::unique_lock<std::shared_mutex> lock(rw_mutex_);
    aliases_.erase(name);
}

void VariableAliasRegistry::clear() {
    std::unique_lock<std::shared_mutex> lock(rw_mutex_);
    aliases_.clear();
}

bool VariableAliasRegistry::has_alias(const std::string& name) const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return aliases_.find(name) != aliases_.end();
}

size_t VariableAliasRegistry::size() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return aliases_.size();
}

std::vector<std::string> VariableAliasRegistry::list_names() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    std::vector<std::string> out;
    out.reserve(aliases_.size());
    for (const auto& [k, _] : aliases_) out.push_back(k);
    std::sort(out.begin(), out.end());
    return out;
}

bool VariableAliasRegistry::find_copy(const std::string& name, AliasDefinition& out) const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    auto it = aliases_.find(name);
    if (it == aliases_.end()) return false;
    out = it->second;
    return true;
}

std::string VariableAliasRegistry::resolve(const std::string& tpl,
                                           const SystemState& state,
                                           size_t max_depth) const {
    return resolve_detailed(tpl, state, max_depth).text;
}

AliasResolveResult VariableAliasRegistry::resolve_detailed(const std::string& tpl,
                                                           const SystemState& state,
                                                           size_t max_depth) const {
    AliasResolveResult report;
    std::vector<std::string> active_stack;
    report.text = resolve_impl(tpl, state, 0, max_depth, active_stack, report);
    return report;
}

std::string VariableAliasRegistry::resolve_impl(const std::string& tpl,
                                                const SystemState& state,
                                                size_t depth,
                                                size_t max_depth,
                                                std::vector<std::string>& active_stack,
                                                AliasResolveResult& report) const {
    std::string out;
    out.reserve(tpl.size());

    size_t i = 0;
    while (i < tpl.size()) {
        // Escape {{ -> { dan }} -> }
        if (tpl[i] == '{' && i + 1 < tpl.size() && tpl[i + 1] == '{') {
            out.push_back('{');
            i += 2;
            continue;
        }
        if (tpl[i] == '}' && i + 1 < tpl.size() && tpl[i + 1] == '}') {
            out.push_back('}');
            i += 2;
            continue;
        }

        if (tpl[i] == '{') {
            const size_t close = tpl.find('}', i + 1);
            if (close != std::string::npos) {
                const std::string token = tpl.substr(i + 1, close - i - 1);
                if (token.find('{') == std::string::npos && token.find('\n') == std::string::npos) {
                    const size_t bar = token.find('|');
                    const bool has_default = (bar != std::string::npos);
                    const std::string name = has_default ? token.substr(0, bar) : token;
                    const std::string fallback = has_default ? token.substr(bar + 1) : "";

                    if (is_valid_placeholder_name(name)) {
                        // [A] Referensi langsung ke SystemState: {state.key}
                        if (name.rfind("state.", 0) == 0) {
                            const std::string skey = name.substr(6);
                            const std::string val = state.has(skey) ? state.get_string(skey) : "";
                            if (!val.empty()) {
                                out += val;
                            } else if (has_default) {
                                out += fallback;
                            }
                            i = close + 1;
                            continue;
                        }

                        // [B] Alias terdaftar
                        AliasDefinition def;
                        if (find_copy(name, def)) {
                            if (std::find(active_stack.begin(), active_stack.end(), name) != active_stack.end()) {
                                report.cycle_detected = true;
                                out += has_default ? fallback : ("{" + token + "}");
                                i = close + 1;
                                continue;
                            }
                            if (depth >= max_depth) {
                                report.depth_exceeded = true;
                                out += has_default ? fallback : ("{" + token + "}");
                                i = close + 1;
                                continue;
                            }

                            push_unique(report.resolved_aliases, name);
                            std::string resolved;
                            switch (def.kind) {
                                case AliasKind::Static:
                                    if (def.expand_nested) {
                                        active_stack.push_back(name);
                                        resolved = resolve_impl(def.value, state, depth + 1,
                                                                max_depth, active_stack, report);
                                        active_stack.pop_back();
                                    } else {
                                        resolved = def.value;
                                    }
                                    break;
                                case AliasKind::State:
                                    if (state.has(def.value)) {
                                        resolved = state.get_string(def.value);
                                    }
                                    if (resolved.empty()) resolved = def.default_value;
                                    break;
                                case AliasKind::Dynamic:
                                    if (def.provider) resolved = def.provider(state);
                                    if (resolved.empty()) resolved = def.default_value;
                                    break;
                            }

                            if (resolved.empty() && has_default) {
                                resolved = fallback;
                            }
                            out += resolved;
                            i = close + 1;
                            continue;
                        }

                        // [C] Token valid tapi belum terdaftar
                        push_unique(report.unresolved_tokens, name);
                        if (has_default) {
                            out += fallback;
                            i = close + 1;
                            continue;
                        }
                    }
                }
            }
        }

        out.push_back(tpl[i]);
        ++i;
    }

    return out;
}

void VariableAliasRegistry::load_from_json_string(const std::string& json_text) {
    json j = json::parse(json_text);
    if (!j.is_object()) {
        throw std::runtime_error("root JSON alias harus object");
    }

    const json* map_obj = &j;
    if (j.contains("aliases")) {
        if (!j["aliases"].is_object()) {
            throw std::runtime_error("field 'aliases' harus object");
        }
        map_obj = &j["aliases"];
    }

    std::vector<AliasDefinition> parsed;
    parsed.reserve(map_obj->size());

    for (auto it = map_obj->begin(); it != map_obj->end(); ++it) {
        const std::string& name = it.key();
        const json& val = it.value();

        AliasDefinition def;
        def.name = name;

        if (val.is_string() || val.is_array()) {
            def.kind          = AliasKind::Static;
            def.value         = json_text_or_lines(val, "alias '" + name + "'");
            def.expand_nested = true;
        } else if (val.is_object()) {
            def.description = val.value("description", "");
            if (val.contains("state_key")) {
                if (!val["state_key"].is_string() || val["state_key"].get<std::string>().empty()) {
                    throw std::runtime_error("alias '" + name + "': state_key harus string non-empty");
                }
                def.kind  = AliasKind::State;
                def.value = val["state_key"].get<std::string>();
                if (val.contains("default")) {
                    def.default_value = json_scalar_to_string(val["default"]);
                }
                def.expand_nested = false;
            } else if (val.contains("value")) {
                def.kind          = AliasKind::Static;
                def.value         = json_text_or_lines(val["value"], "alias '" + name + "'.value");
                def.expand_nested = val.value("expand", true);
                if (val.contains("default")) {
                    def.default_value = json_scalar_to_string(val["default"]);
                }
            } else {
                throw std::runtime_error("alias '" + name + "' wajib punya 'value' atau 'state_key'");
            }
        } else {
            throw std::runtime_error("alias '" + name + "' harus string, array of string, atau object");
        }

        // Validasi lebih awal sebelum mengubah isi registry (atomik saat gagal parse)
        if (!is_valid_placeholder_name(def.name) || def.name.rfind("state.", 0) == 0) {
            throw std::runtime_error("nama alias tidak valid: '" + def.name + "'");
        }
        parsed.push_back(std::move(def));
    }

    std::unique_lock<std::shared_mutex> lock(rw_mutex_);
    for (auto& def : parsed) {
        aliases_[def.name] = std::move(def);
    }
}

void VariableAliasRegistry::load_from_json_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("tidak bisa membuka file alias: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    try {
        load_from_json_string(ss.str());
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

} // namespace simulacrum::intent