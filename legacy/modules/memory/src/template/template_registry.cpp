#include "memory/template_registry.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace simulacrum::memory {

const char* field_type_name(FieldType t) {
    switch (t) {
        case FieldType::String:      return "string";
        case FieldType::Int:         return "int";
        case FieldType::Float:       return "float";
        case FieldType::Bool:        return "bool";
        case FieldType::Enum:        return "enum";
        case FieldType::StringArray: return "string_array";
        case FieldType::IntArray:    return "int_array";
        case FieldType::Object:      return "object";
    }
    return "string";
}

bool parse_field_type(const std::string& s, FieldType& out) {
    if (s == "string")       { out = FieldType::String;      return true; }
    if (s == "int")          { out = FieldType::Int;         return true; }
    if (s == "float")        { out = FieldType::Float;       return true; }
    if (s == "bool")         { out = FieldType::Bool;        return true; }
    if (s == "enum")         { out = FieldType::Enum;        return true; }
    if (s == "string_array") { out = FieldType::StringArray; return true; }
    if (s == "int_array")    { out = FieldType::IntArray;    return true; }
    if (s == "object")       { out = FieldType::Object;      return true; }
    return false;
}

namespace {

bool is_valid_json_int(const Json& v) {
    return (v.is_number_integer() || v.is_number_unsigned()) && !v.is_boolean();
}

bool is_valid_json_number(const Json& v) {
    return v.is_number() && !v.is_boolean();
}

bool validate_value_against_spec(const FieldSpec& spec, const Json& val,
                                 const std::string& path, std::string& err_out);

FieldSpec parse_or_merge_field_spec(const FieldSpec* base, const Json& j,
                                    const std::string& path) {
    if (!j.is_object()) {
        throw std::runtime_error("Field spec '" + path + "' harus JSON object");
    }

    FieldSpec spec = base ? *base : FieldSpec{};

    if (j.contains("type")) {
        FieldType parsed = FieldType::String;
        if (!j["type"].is_string() || !parse_field_type(j["type"].get<std::string>(), parsed)) {
            throw std::runtime_error("Field '" + path + "': type tidak dikenal");
        }
        if (base && parsed != base->type) {
            throw std::runtime_error("Field '" + path + "': child tidak boleh mengubah type '" +
                                     field_type_name(base->type) + "' menjadi '" +
                                     field_type_name(parsed) + "'");
        }
        spec.type = parsed;
    } else if (!base) {
        throw std::runtime_error("Field baru '" + path + "' wajib menyertakan 'type'");
    }

    if (j.contains("required")) {
        spec.required = j["required"].get<bool>();
        // An explicit required=true overrides an inherited default: the caller must
        // supply the field. Otherwise a parent default silently satisfies it.
        if (spec.required && base && base->has_default && !j.contains("default")) {
            spec.has_default   = false;
            spec.default_value = nullptr;
        }
    }
    if (j.contains("nullable")) spec.nullable = j["nullable"].get<bool>();

    if (j.contains("values")) {
        if (!j["values"].is_array() || j["values"].empty()) {
            throw std::runtime_error("Field '" + path + "': 'values' harus array string non-empty");
        }
        spec.enum_values.clear();
        for (const auto& ev : j["values"]) {
            spec.enum_values.push_back(ev.get<std::string>());
        }
    }
    if (spec.type == FieldType::Enum && spec.enum_values.empty()) {
        throw std::runtime_error("Field enum '" + path + "' wajib memiliki 'values'");
    }

    if (j.contains("min_length")) spec.min_length = j["min_length"].get<size_t>();
    if (j.contains("max_length")) spec.max_length = j["max_length"].get<size_t>();
    if (j.contains("min"))        spec.min_number = j["min"].get<double>();
    if (j.contains("max"))        spec.max_number = j["max"].get<double>();

    if (j.contains("properties")) {
        if (spec.type != FieldType::Object) {
            throw std::runtime_error("Field '" + path + "': 'properties' hanya valid untuk type='object'");
        }
        if (!j["properties"].is_object()) {
            throw std::runtime_error("Field '" + path + "': 'properties' harus JSON object");
        }
        for (auto it = j["properties"].begin(); it != j["properties"].end(); ++it) {
            auto base_it = spec.properties.find(it.key());
            const FieldSpec* sub_base = (base_it != spec.properties.end()) ? &base_it->second : nullptr;
            spec.properties[it.key()] =
                parse_or_merge_field_spec(sub_base, it.value(), path + "." + it.key());
        }
    }

    if (j.contains("default")) {
        spec.has_default   = true;
        spec.default_value = j["default"];
    }

    if (spec.has_default) {
        std::string verr;
        if (!validate_value_against_spec(spec, spec.default_value, path + ".default", verr)) {
            throw std::runtime_error("Nilai default tidak valid pada '" + path + "': " + verr);
        }
    }

    return spec;
}

bool validate_value_against_spec(const FieldSpec& spec, const Json& val,
                                 const std::string& path, std::string& err_out) {
    if (val.is_null()) {
        if (spec.nullable) return true;
        err_out = path + " tidak boleh null";
        return false;
    }

    switch (spec.type) {
        case FieldType::String:
            if (!val.is_string()) { err_out = path + " harus string"; return false; }
            {
                const auto& s = val.get_ref<const std::string&>();
                if (spec.min_length && s.size() < *spec.min_length) {
                    err_out = path + " panjang kurang dari min_length";
                    return false;
                }
                if (spec.max_length && s.size() > *spec.max_length) {
                    err_out = path + " panjang melebihi max_length";
                    return false;
                }
            }
            return true;

        case FieldType::Int:
            if (!is_valid_json_int(val)) { err_out = path + " harus integer"; return false; }
            {
                const double n = val.get<double>();
                if (spec.min_number && n < *spec.min_number) { err_out = path + " < min"; return false; }
                if (spec.max_number && n > *spec.max_number) { err_out = path + " > max"; return false; }
            }
            return true;

        case FieldType::Float:
            if (!is_valid_json_number(val)) { err_out = path + " harus number"; return false; }
            {
                const double n = val.get<double>();
                if (!std::isfinite(n)) { err_out = path + " harus finite"; return false; }
                if (spec.min_number && n < *spec.min_number) { err_out = path + " < min"; return false; }
                if (spec.max_number && n > *spec.max_number) { err_out = path + " > max"; return false; }
            }
            return true;

        case FieldType::Bool:
            if (!val.is_boolean()) { err_out = path + " harus boolean"; return false; }
            return true;

        case FieldType::Enum:
            if (!val.is_string()) { err_out = path + " harus string enum"; return false; }
            {
                const auto& s = val.get_ref<const std::string&>();
                if (std::find(spec.enum_values.begin(), spec.enum_values.end(), s) ==
                    spec.enum_values.end()) {
                    err_out = path + " nilai '" + s + "' bukan anggota enum yang valid";
                    return false;
                }
            }
            return true;

        case FieldType::StringArray:
            if (!val.is_array()) { err_out = path + " harus array string"; return false; }
            if (spec.min_length && val.size() < *spec.min_length) {
                err_out = path + " jumlah elemen < min_length";
                return false;
            }
            if (spec.max_length && val.size() > *spec.max_length) {
                err_out = path + " jumlah elemen > max_length";
                return false;
            }
            for (const auto& item : val) {
                if (!item.is_string()) { err_out = path + " semua elemen harus string"; return false; }
            }
            return true;

        case FieldType::IntArray:
            if (!val.is_array()) { err_out = path + " harus array integer"; return false; }
            for (const auto& item : val) {
                if (!is_valid_json_int(item)) { err_out = path + " semua elemen harus integer"; return false; }
            }
            return true;

        case FieldType::Object:
            if (!val.is_object()) { err_out = path + " harus object"; return false; }
            for (const auto& [pk, pspec] : spec.properties) {
                auto it = val.find(pk);
                if (it == val.end()) {
                    if (pspec.required && !pspec.has_default) {
                        err_out = path + "." + pk + " wajib diisi";
                        return false;
                    }
                    continue;
                }
                if (!validate_value_against_spec(pspec, *it, path + "." + pk, err_out)) {
                    return false;
                }
            }
            return true;
    }
    return false;
}

bool materialize_object(const std::map<std::string, FieldSpec>& specs,
                        const Json& input_obj,
                        bool allow_extra,
                        const std::string& prefix,
                        Json& out_obj,
                        std::string& err_out) {
    if (!input_obj.is_object()) {
        err_out = prefix + " harus berupa JSON object";
        return false;
    }

    out_obj = Json::object();

    // Cek extra fields
    if (!allow_extra) {
        for (auto it = input_obj.begin(); it != input_obj.end(); ++it) {
            if (specs.find(it.key()) == specs.end()) {
                err_out = "Field tidak dikenal '" + prefix + "." + it.key() +
                          "' (allow_extra_fields=false)";
                return false;
            }
        }
    } else {
        for (auto it = input_obj.begin(); it != input_obj.end(); ++it) {
            if (specs.find(it.key()) == specs.end()) {
                out_obj[it.key()] = it.value();
            }
        }
    }

    for (const auto& [key, spec] : specs) {
        const std::string fpath = prefix + "." + key;
        auto it = input_obj.find(key);
        Json val;
        if (it != input_obj.end()) {
            val = *it;
        } else if (spec.has_default) {
            val = spec.default_value;
        } else if (spec.required) {
            err_out = "Field wajib '" + fpath + "' tidak diisi dan tidak memiliki default";
            return false;
        } else {
            continue;
        }

        // Rekursif materialisasi default untuk object bersarang
        if (spec.type == FieldType::Object && val.is_object() && !spec.properties.empty()) {
            Json sub_out;
            if (!materialize_object(spec.properties, val, allow_extra, fpath, sub_out, err_out)) {
                return false;
            }
            val = std::move(sub_out);
        }

        if (!validate_value_against_spec(spec, val, fpath, err_out)) {
            return false;
        }
        out_obj[key] = std::move(val);
    }
    return true;
}

void fill_missing_defaults_recursive(const std::map<std::string, FieldSpec>& specs, Json& target) {
    if (!target.is_object()) target = Json::object();
    for (const auto& [key, spec] : specs) {
        auto it = target.find(key);
        if (it == target.end()) {
            if (spec.has_default) target[key] = spec.default_value;
        } else if (spec.type == FieldType::Object && it->is_object() && !spec.properties.empty()) {
            fill_missing_defaults_recursive(spec.properties, *it);
        }
    }
}

std::vector<std::string> split_dot_path(const std::string& path) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= path.size()) {
        size_t dot = path.find('.', start);
        if (dot == std::string::npos) {
            parts.push_back(path.substr(start));
            break;
        }
        parts.push_back(path.substr(start, dot - start));
        start = dot + 1;
    }
    return parts;
}

bool field_path_exists(const CompiledTemplate& tpl, const std::string& dot_path) {
    auto parts = split_dot_path(dot_path);
    if (parts.size() < 2) return false;

    const std::map<std::string, FieldSpec>* cur = nullptr;
    if (parts[0] == "metadata")         cur = &tpl.metadata_fields;
    else if (parts[0] == "llm_content") cur = &tpl.llm_content_fields;
    else return false;

    for (size_t i = 1; i < parts.size(); ++i) {
        auto it = cur->find(parts[i]);
        if (it == cur->end()) return false;
        if (i + 1 < parts.size()) {
            if (it->second.type != FieldType::Object) return false;
            cur = &it->second.properties;
        }
    }
    return true;
}

const Json* resolve_record_path(const MemoryRecord& rec, const std::string& dot_path) {
    auto parts = split_dot_path(dot_path);
    if (parts.size() < 2) return nullptr;

    const Json* cur = nullptr;
    if (parts[0] == "metadata")         cur = &rec.metadata;
    else if (parts[0] == "llm_content") cur = &rec.llm_content;
    else return nullptr;

    for (size_t i = 1; i < parts.size(); ++i) {
        if (!cur || !cur->is_object()) return nullptr;
        auto it = cur->find(parts[i]);
        if (it == cur->end()) return nullptr;
        cur = &(*it);
    }
    return cur;
}

std::string json_scalar_to_string(const Json& v) {
    if (v.is_null())    return "";
    if (v.is_string())  return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    if (v.is_number())  return v.dump();
    if (v.is_array()) {
        std::string out;
        for (size_t i = 0; i < v.size(); ++i) {
            if (i > 0) out += " ";
            out += json_scalar_to_string(v[i]);
        }
        return out;
    }
    return v.dump();
}

void merge_policy(MemorySystemPolicy& dst, const Json& jp, const std::string& tid) {
    if (!jp.is_object()) {
        throw std::runtime_error("Template '" + tid + "': memory_system harus object");
    }
    if (jp.contains("layer")) {
        MemoryLayer l = MemoryLayer::Surface;
        if (!jp["layer"].is_string() || !parse_layer(jp["layer"].get<std::string>(), l)) {
            throw std::runtime_error("Template '" + tid + "': memory_system.layer tidak valid");
        }
        dst.layer = l;
    }
    if (jp.contains("searchable"))         dst.searchable = jp["searchable"].get<bool>();
    if (jp.contains("id_prefix"))          dst.id_prefix = jp["id_prefix"].get<std::string>();
    if (jp.contains("storage_group"))      dst.storage_group = jp["storage_group"].get<std::string>();
    if (jp.contains("epistemic_enabled"))  dst.epistemic_enabled = jp["epistemic_enabled"].get<bool>();
    if (jp.contains("allow_extra_fields")) dst.allow_extra_fields = jp["allow_extra_fields"].get<bool>();

    if (jp.contains("default_epistemic")) {
        EpistemicLevel ep = EpistemicLevel::None;
        if (!jp["default_epistemic"].is_string() ||
            !parse_epistemic(jp["default_epistemic"].get<std::string>(), ep)) {
            throw std::runtime_error("Template '" + tid + "': default_epistemic tidak valid");
        }
        dst.default_epistemic = ep;
    }
    if (jp.contains("allowed_statuses")) {
        if (!jp["allowed_statuses"].is_array() || jp["allowed_statuses"].empty()) {
            throw std::runtime_error("Template '" + tid + "': allowed_statuses harus array non-empty");
        }
        dst.allowed_statuses.clear();
        for (const auto& s : jp["allowed_statuses"]) {
            dst.allowed_statuses.push_back(s.get<std::string>());
        }
    }
    if (jp.contains("default_status")) {
        dst.default_status = jp["default_status"].get<std::string>();
    }
    if (jp.contains("embed_fields")) {
        if (!jp["embed_fields"].is_array()) {
            throw std::runtime_error("Template '" + tid + "': embed_fields harus array");
        }
        dst.embed_fields.clear();
        for (const auto& f : jp["embed_fields"]) {
            dst.embed_fields.push_back(f.get<std::string>());
        }
    }
    if (jp.contains("search_index_fields")) {
        if (!jp["search_index_fields"].is_array()) {
            throw std::runtime_error("Template '" + tid + "': search_index_fields harus array");
        }
        bool incremental = false;
        std::vector<std::string> items;
        for (const auto& f : jp["search_index_fields"]) {
            std::string s = f.get<std::string>();
            if (!s.empty() && s[0] == '+') incremental = true;
            items.push_back(std::move(s));
        }
        if (incremental) {
            for (const auto& s : items) {
                std::string clean = (!s.empty() && s[0] == '+') ? s.substr(1) : s;
                if (std::find(dst.search_index_fields.begin(), dst.search_index_fields.end(), clean) ==
                    dst.search_index_fields.end()) {
                    dst.search_index_fields.push_back(std::move(clean));
                }
            }
        } else {
            dst.search_index_fields = std::move(items);
        }
    }
}

void merge_render(RenderSpec& dst, const Json& jr, const std::string& tid) {
    if (!jr.is_object()) {
        throw std::runtime_error("Template '" + tid + "': render harus object");
    }
    if (jr.contains("item"))           dst.item_template = jr["item"].get<std::string>();
    if (jr.contains("conflict_badge")) dst.conflict_badge = jr["conflict_badge"].get<std::string>();
    if (jr.contains("epistemic_labels") && jr["epistemic_labels"].is_object()) {
        for (auto it = jr["epistemic_labels"].begin(); it != jr["epistemic_labels"].end(); ++it) {
            dst.epistemic_labels[it.key()] = it.value().get<std::string>();
        }
    }
}

} // namespace

void TemplateRegistry::clear() {
    raw_templates_.clear();
    compiled_templates_.clear();
    compiled_ = false;
}

Result<void> TemplateRegistry::add_definitions_from_json(const std::string& json_text) {
    try {
        Json j = Json::parse(json_text);
        if (!j.is_object() || !j.contains("templates") || !j["templates"].is_object()) {
            return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                       "File template JSON wajib berisi object 'templates'");
        }
        const int version = j.value("version", 1);
        if (version != 1) {
            return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                       "Versi skema template tidak didukung: " + std::to_string(version));
        }

        const auto& tmap = j["templates"];
        for (auto it = tmap.begin(); it != tmap.end(); ++it) {
            const std::string tid = it.key();
            if (tid.empty() || !it.value().is_object()) {
                return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                           "Definisi template tidak valid untuk key '" + tid + "'");
            }
            if (raw_templates_.count(tid)) {
                return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                           "Template duplikat: '" + tid + "'");
            }
            // Tolak percobaan mendefinisikan blok 'system' di dalam 'fields'
            if (it.value().contains("fields") && it.value()["fields"].is_object() &&
                it.value()["fields"].contains("system")) {
                return Result<void>::error(
                    MemoryStatus::ErrorTemplateInvalid,
                    "Template '" + tid + "': zona 'system' terkunci oleh engine dan tidak boleh didefinisikan di 'fields'");
            }

            RawTemplate rt;
            rt.id          = tid;
            rt.extends_id  = it.value().value("extends", "");
            rt.is_abstract = it.value().value("abstract", false);
            rt.raw_json    = it.value();
            raw_templates_.emplace(tid, std::move(rt));
        }

        compiled_ = false;
        return Result<void>::success();
    } catch (const std::exception& e) {
        return Result<void>::error(MemoryStatus::ErrorTemplateInvalid, e.what());
    }
}

Result<void> TemplateRegistry::add_definitions_from_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                   "Tidak dapat membuka file template: " + path);
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return add_definitions_from_json(ss.str());
}

Result<void> TemplateRegistry::add_definitions_from_directory(const std::string& dir_path) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir_path, ec)) {
        return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                   "Direktori template tidak ditemukan: " + dir_path);
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir_path, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        if (auto r = add_definitions_from_file(file.string()); !r) return r;
    }
    return Result<void>::success();
}

Result<void> TemplateRegistry::load_builtin_lam_v2() {
    clear();
    if (auto r = add_definitions_from_json(builtin_lam_v2_json()); !r) return r;
    return compile();
}

Result<void> TemplateRegistry::compile() {
    if (raw_templates_.empty()) {
        return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                   "Tidak ada definisi template yang dimuat");
    }

    try {
        // 1. Validasi referensi parent & topological sort (anti-siklus)
        std::map<std::string, int> indeg;
        std::map<std::string, std::vector<std::string>> children;
        for (const auto& [id, rt] : raw_templates_) {
            indeg[id] = 0;
        }
        for (const auto& [id, rt] : raw_templates_) {
            if (rt.extends_id.empty()) continue;
            if (rt.extends_id == id) {
                return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                           "Template '" + id + "' tidak boleh mewarisi dirinya sendiri");
            }
            if (!raw_templates_.count(rt.extends_id)) {
                return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                           "Template '" + id + "' mereferensikan parent tidak dikenal: '" +
                                           rt.extends_id + "'");
            }
            children[rt.extends_id].push_back(id);
            ++indeg[id];
        }

        std::set<std::string> ready;
        for (const auto& [id, d] : indeg) {
            if (d == 0) ready.insert(id);
        }

        std::vector<std::string> order;
        order.reserve(raw_templates_.size());
        while (!ready.empty()) {
            std::string cur = *ready.begin();
            ready.erase(ready.begin());
            order.push_back(cur);
            for (const auto& ch : children[cur]) {
                if (--indeg[ch] == 0) ready.insert(ch);
            }
        }

        if (order.size() != raw_templates_.size()) {
            return Result<void>::error(MemoryStatus::ErrorTemplateInvalid,
                                       "Terdeteksi siklus pewarisan (extends) pada definisi template");
        }

        // 2. Kompilasi berurutan dari Parent ke Child
        std::map<std::string, CompiledTemplate> next_compiled;
        for (const auto& id : order) {
            const auto& rt = raw_templates_.at(id);
            CompiledTemplate ct;
            if (!rt.extends_id.empty()) {
                ct = next_compiled.at(rt.extends_id);
            }
            ct.template_id = id;
            ct.parent_id   = rt.extends_id;
            ct.is_abstract = rt.is_abstract;

            if (rt.raw_json.contains("memory_system")) {
                merge_policy(ct.policy, rt.raw_json["memory_system"], id);
            }

            if (rt.raw_json.contains("fields")) {
                const auto& jf = rt.raw_json["fields"];
                if (!jf.is_object()) {
                    throw std::runtime_error("Template '" + id + "': fields harus object");
                }
                for (auto it = jf.begin(); it != jf.end(); ++it) {
                    if (it.key() != "metadata" && it.key() != "llm_content") {
                        throw std::runtime_error("Template '" + id + "': zona field tidak diizinkan '" +
                                                 it.key() + "' (hanya 'metadata' dan 'llm_content')");
                    }
                }
                if (jf.contains("metadata") && jf["metadata"].is_object()) {
                    for (auto it = jf["metadata"].begin(); it != jf["metadata"].end(); ++it) {
                        auto base_it = ct.metadata_fields.find(it.key());
                        const FieldSpec* base = (base_it != ct.metadata_fields.end()) ? &base_it->second : nullptr;
                        ct.metadata_fields[it.key()] =
                            parse_or_merge_field_spec(base, it.value(), id + ".metadata." + it.key());
                    }
                }
                if (jf.contains("llm_content") && jf["llm_content"].is_object()) {
                    for (auto it = jf["llm_content"].begin(); it != jf["llm_content"].end(); ++it) {
                        auto base_it = ct.llm_content_fields.find(it.key());
                        const FieldSpec* base = (base_it != ct.llm_content_fields.end()) ? &base_it->second : nullptr;
                        ct.llm_content_fields[it.key()] =
                            parse_or_merge_field_spec(base, it.value(), id + ".llm_content." + it.key());
                    }
                }
            }

            if (rt.raw_json.contains("render")) {
                merge_render(ct.render, rt.raw_json["render"], id);
            }

            // Validasi final untuk template konkret (non-abstract)
            if (!ct.is_abstract) {
                if (ct.policy.storage_group.empty()) {
                    throw std::runtime_error("Template '" + id + "': storage_group wajib diisi");
                }
                if (ct.policy.id_prefix.empty()) {
                    throw std::runtime_error("Template '" + id + "': id_prefix wajib diisi");
                }
                if (std::find(ct.policy.allowed_statuses.begin(), ct.policy.allowed_statuses.end(),
                              ct.policy.default_status) == ct.policy.allowed_statuses.end()) {
                    throw std::runtime_error("Template '" + id + "': default_status '" +
                                             ct.policy.default_status + "' tidak ada di allowed_statuses");
                }
                if (ct.policy.searchable && ct.policy.embed_fields.empty()) {
                    throw std::runtime_error("Template '" + id + "': searchable=true wajib memiliki embed_fields");
                }
                for (const auto& ef : ct.policy.embed_fields) {
                    if (!field_path_exists(ct, ef)) {
                        throw std::runtime_error("Template '" + id + "': embed_field tidak ditemukan: '" + ef + "'");
                    }
                }
                for (const auto& sf : ct.policy.search_index_fields) {
                    if (!field_path_exists(ct, sf)) {
                        throw std::runtime_error("Template '" + id + "': search_index_field tidak ditemukan: '" + sf + "'");
                    }
                }
            }

            next_compiled.emplace(id, std::move(ct));
        }

        compiled_templates_ = std::move(next_compiled);
        compiled_           = true;
        return Result<void>::success();
    } catch (const std::exception& e) {
        return Result<void>::error(MemoryStatus::ErrorTemplateInvalid, e.what());
    }
}

const CompiledTemplate* TemplateRegistry::find(const std::string& template_id) const {
    auto it = compiled_templates_.find(template_id);
    return it != compiled_templates_.end() ? &it->second : nullptr;
}

std::vector<std::string> TemplateRegistry::template_ids() const {
    std::vector<std::string> out;
    out.reserve(compiled_templates_.size());
    for (const auto& [k, _] : compiled_templates_) out.push_back(k);
    return out;
}

std::vector<std::string> TemplateRegistry::searchable_storage_groups() const {
    std::set<std::string> groups;
    for (const auto& [_, ct] : compiled_templates_) {
        if (!ct.is_abstract && ct.policy.searchable) {
            groups.insert(ct.policy.storage_group);
        }
    }
    return {groups.begin(), groups.end()};
}

std::vector<std::string> TemplateRegistry::all_storage_groups() const {
    std::set<std::string> groups;
    for (const auto& [_, ct] : compiled_templates_) {
        if (!ct.is_abstract) groups.insert(ct.policy.storage_group);
    }
    return {groups.begin(), groups.end()};
}

Result<MaterializedInput> TemplateRegistry::materialize_and_validate(
        const std::string& template_id,
        const Json& input_payload) const {
    if (!compiled_) {
        return Result<MaterializedInput>::error(MemoryStatus::ErrorTemplateInvalid,
                                                "TemplateRegistry belum di-compile()");
    }
    const auto* tpl = find(template_id);
    if (!tpl) {
        return Result<MaterializedInput>::error(MemoryStatus::ErrorTemplateNotFound,
                                                "Template tidak ditemukan: '" + template_id + "'");
    }
    if (tpl->is_abstract) {
        return Result<MaterializedInput>::error(MemoryStatus::ErrorTemplateAbstract,
                                                "Template abstract '" + template_id + "' tidak dapat diinstansiasi");
    }
    if (!input_payload.is_object()) {
        return Result<MaterializedInput>::error(MemoryStatus::ErrorValidationFailed,
                                                "Payload input harus JSON object");
    }
    if (input_payload.contains("system")) {
        return Result<MaterializedInput>::error(
            MemoryStatus::ErrorValidationFailed,
            "Input dilarang menyertakan zona 'system' (zona 'system' dikelola eksklusif oleh engine)");
    }

    const Json meta_in = input_payload.contains("metadata") ? input_payload["metadata"] : Json::object();
    const Json llm_in  = input_payload.contains("llm_content") ? input_payload["llm_content"] : Json::object();

    MaterializedInput out;
    std::string err;
    if (!materialize_object(tpl->metadata_fields, meta_in, tpl->policy.allow_extra_fields,
                            "metadata", out.metadata, err)) {
        return Result<MaterializedInput>::error(MemoryStatus::ErrorValidationFailed, std::move(err));
    }
    if (!materialize_object(tpl->llm_content_fields, llm_in, tpl->policy.allow_extra_fields,
                            "llm_content", out.llm_content, err)) {
        return Result<MaterializedInput>::error(MemoryStatus::ErrorValidationFailed, std::move(err));
    }

    if (tpl->policy.epistemic_enabled) {
        out.resolved_epistemic = tpl->policy.default_epistemic;
        if (input_payload.contains("epistemic") && !input_payload["epistemic"].is_null()) {
            if (!input_payload["epistemic"].is_string() ||
                !parse_epistemic(input_payload["epistemic"].get<std::string>(), out.resolved_epistemic) ||
                out.resolved_epistemic == EpistemicLevel::None) {
                return Result<MaterializedInput>::error(
                    MemoryStatus::ErrorValidationFailed,
                    "epistemic harus 'user_fact', 'observation', atau 'hypothesis'");
            }
        }
    } else {
        out.resolved_epistemic = EpistemicLevel::None;
    }

    return Result<MaterializedInput>::success(std::move(out));
}

void TemplateRegistry::apply_missing_defaults(const std::string& template_id,
                                              MemoryRecord& record) const {
    const auto* tpl = find(template_id);
    if (!tpl) return;
    fill_missing_defaults_recursive(tpl->metadata_fields, record.metadata);
    fill_missing_defaults_recursive(tpl->llm_content_fields, record.llm_content);
}

std::string TemplateRegistry::extract_embed_text(const std::string& template_id,
                                                 const MemoryRecord& record) const {
    const auto* tpl = find(template_id);
    if (!tpl) return {};
    std::string combined;
    for (const auto& path : tpl->policy.embed_fields) {
        const Json* val = resolve_record_path(record, path);
        if (!val || val->is_null()) continue;
        std::string part = json_scalar_to_string(*val);
        if (part.empty()) continue;
        if (!combined.empty()) combined += "\n";
        combined += part;
    }
    return combined;
}

std::unordered_map<std::string, std::string> TemplateRegistry::extract_search_metadata(
        const std::string& template_id,
        const MemoryRecord& record) const {
    std::unordered_map<std::string, std::string> out;
    out["template_id"]      = record.system.template_id;
    out["storage_group"]    = record.system.storage_group;
    out["lifecycle_status"] = record.system.lifecycle_status;
    out["has_conflict"]     = record.system.has_conflict ? "1" : "0";
    if (record.system.epistemic != EpistemicLevel::None) {
        out["epistemic"] = epistemic_name(record.system.epistemic);
    }

    const auto* tpl = find(template_id);
    if (!tpl) return out;
    for (const auto& path : tpl->policy.search_index_fields) {
        const Json* val = resolve_record_path(record, path);
        if (!val || val->is_null()) continue;
        out[path] = json_scalar_to_string(*val);
    }
    return out;
}

std::string TemplateRegistry::render_record(const MemoryRecord& record) const {
    const auto* tpl = find(record.system.template_id);
    if (!tpl || tpl->render.item_template.empty()) {
        return record.llm_content.dump();
    }

    const std::string& fmt = tpl->render.item_template;
    std::string out;
    out.reserve(fmt.size() + 128);

    size_t i = 0;
    while (i < fmt.size()) {
        if (fmt[i] == '{') {
            size_t close = fmt.find('}', i + 1);
            if (close != std::string::npos) {
                const std::string expr = fmt.substr(i + 1, close - i - 1);
                const size_t bar = expr.find('|');
                const std::string path = (bar == std::string::npos) ? expr : expr.substr(0, bar);
                const std::string mod  = (bar == std::string::npos) ? ""   : expr.substr(bar + 1);

                std::string replacement;
                if (path == "system.epistemic_label") {
                    const std::string ename = epistemic_name(record.system.epistemic);
                    auto lit = tpl->render.epistemic_labels.find(ename);
                    replacement = (lit != tpl->render.epistemic_labels.end()) ? lit->second : ename;
                } else if (path == "system.conflict_badge") {
                    replacement = record.system.has_conflict ? tpl->render.conflict_badge : "";
                } else if (path == "system.memory_id") {
                    replacement = record.system.memory_id;
                } else if (path == "system.lifecycle_status") {
                    replacement = record.system.lifecycle_status;
                } else if (const Json* v = resolve_record_path(record, path)) {
                    if (!v->is_null()) {
                        if (v->is_array() && mod.rfind("bullet:", 0) == 0) {
                            const std::string prefix = mod.substr(7);
                            for (size_t idx = 0; idx < v->size(); ++idx) {
                                if (idx > 0) replacement += "\n";
                                replacement += prefix + json_scalar_to_string((*v)[idx]);
                            }
                        } else if (v->is_array() && mod.rfind("join:", 0) == 0) {
                            const std::string sep = mod.substr(5);
                            for (size_t idx = 0; idx < v->size(); ++idx) {
                                if (idx > 0) replacement += sep;
                                replacement += json_scalar_to_string((*v)[idx]);
                            }
                        } else {
                            replacement = json_scalar_to_string(*v);
                        }
                    }
                }
                out += replacement;
                i = close + 1;
                continue;
            }
        }
        out.push_back(fmt[i]);
        ++i;
    }
    return out;
}

std::string TemplateRegistry::builtin_lam_v2_json() {
    return R"JSON({
  "version": 1,
  "templates": {
    "memory.root": {
      "abstract": true,
      "memory_system": {
        "layer": "surface",
        "searchable": true,
        "id_prefix": "M-",
        "storage_group": "general",
        "allowed_statuses": ["active", "superseded", "archived"],
        "default_status": "active",
        "epistemic_enabled": true,
        "default_epistemic": "observation",
        "allow_extra_fields": false,
        "embed_fields": [],
        "search_index_fields": ["metadata.topic_id"]
      },
      "fields": {
        "metadata": {
          "topic_id": { "type": "string", "default": "" }
        },
        "llm_content": {
          "topic_label": { "type": "string", "default": "Global" }
        }
      }
    },

    "atomic": {
      "extends": "memory.root",
      "abstract": true,
      "memory_system": {
        "layer": "surface",
        "searchable": true,
        "id_prefix": "M-",
        "embed_fields": ["llm_content.text"],
        "search_index_fields": ["+metadata.scope", "+metadata.domain"]
      },
      "fields": {
        "metadata": {
          "scope":                  { "type": "enum", "values": ["global", "topic"], "default": "topic", "required": true },
          "domain":                 { "type": "string", "default": "Umum" },
          "entities":               { "type": "string_array", "default": [] },
          "priority_marked":        { "type": "bool", "default": false },
          "origin_episode_id":      { "type": "string", "default": "" },
          "supporting_episode_ids": { "type": "string_array", "default": [] },
          "doc_ref": {
            "type": "object",
            "nullable": true,
            "properties": {
              "document_id": { "type": "string", "required": true },
              "section_id":  { "type": "string", "required": true }
            }
          }
        },
        "llm_content": {
          "kind_label":  { "type": "string", "default": "Memori" },
          "source_hint": { "type": "string", "nullable": true },
          "text":        { "type": "string", "required": true, "min_length": 1 }
        }
      },
      "render": {
        "item": "- [{llm_content.kind_label} | {llm_content.topic_label} | {system.epistemic_label}{system.conflict_badge}] {llm_content.text}"
      }
    },

    "atomic.decision": {
      "extends": "atomic",
      "memory_system": { "storage_group": "decision", "default_epistemic": "user_fact" },
      "fields": {
        "metadata":    { "topic_id":   { "required": true } },
        "llm_content": { "kind_label": { "default": "Keputusan" } }
      }
    },

    "atomic.preference": {
      "extends": "atomic",
      "memory_system": { "storage_group": "preference", "default_epistemic": "user_fact" },
      "fields": {
        "metadata":    { "scope":      { "default": "global" } },
        "llm_content": { "kind_label": { "default": "Preferensi" } }
      }
    },

    "atomic.fact": {
      "extends": "atomic",
      "memory_system": { "storage_group": "fact", "default_epistemic": "user_fact" },
      "fields": {
        "llm_content": { "kind_label": { "default": "Fakta" } }
      }
    },

    "atomic.state": {
      "extends": "atomic",
      "memory_system": { "storage_group": "state", "default_epistemic": "observation" },
      "fields": {
        "llm_content": { "kind_label": { "default": "Status" } }
      }
    },

    "atomic.procedure": {
      "extends": "atomic",
      "memory_system": { "storage_group": "procedure", "default_epistemic": "observation" },
      "fields": {
        "llm_content": { "kind_label": { "default": "Prosedur" } }
      }
    },

    "atomic.doc_anchor": {
      "extends": "atomic",
      "memory_system": {
        "storage_group": "doc_anchor",
        "default_epistemic": "observation",
        "embed_fields": ["llm_content.text", "llm_content.source_hint"]
      },
      "fields": {
        "metadata":    { "doc_ref":     { "nullable": false, "required": true } },
        "llm_content": {
          "kind_label":  { "default": "Jangkar Dokumen" },
          "source_hint": { "nullable": false, "required": true }
        }
      },
      "render": {
        "item": "- [{llm_content.kind_label} | {llm_content.topic_label} | {system.epistemic_label}] {llm_content.text} (Sumber: {llm_content.source_hint})"
      }
    },

    "episode": {
      "extends": "memory.root",
      "abstract": false,
      "memory_system": {
        "layer": "deep",
        "searchable": false,
        "id_prefix": "E-",
        "storage_group": "episode",
        "allowed_statuses": ["active_deep", "archived_cold"],
        "default_status": "active_deep",
        "epistemic_enabled": false,
        "embed_fields": [],
        "search_index_fields": []
      },
      "fields": {
        "metadata": {
          "topic_id":            { "required": true },
          "secondary_topic_ids": { "type": "string_array", "default": [] },
          "prev_episode_id":     { "type": "string", "nullable": true, "default": null },
          "source_turns": {
            "type": "object",
            "required": true,
            "properties": {
              "from_turn": { "type": "int", "required": true },
              "to_turn":   { "type": "int", "required": true }
            }
          },
          "started_at":          { "type": "int", "default": 0 },
          "ended_at":            { "type": "int", "default": 0 },
          "origin_goal_id":      { "type": "int", "default": 0 },
          "episode_kind":        { "type": "string", "default": "conversation" }
        },
        "llm_content": {
          "time_label": { "type": "string", "required": true },
          "title":      { "type": "string", "required": true, "min_length": 1 },
          "summary":    { "type": "string", "required": true, "min_length": 1 },
          "events":     { "type": "string_array", "default": [] }
        }
      },
      "render": {
        "item": "- [Episode | {llm_content.topic_label} | {llm_content.time_label}] {llm_content.title}\n  Ringkasan: {llm_content.summary}\n{llm_content.events|bullet:  * }"
      }
    }
  }
})JSON";
}

} // namespace simulacrum::memory
