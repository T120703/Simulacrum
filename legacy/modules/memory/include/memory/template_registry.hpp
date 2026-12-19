#pragma once

#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::memory {

enum class FieldType : uint8_t {
    String,
    Int,
    Float,
    Bool,
    Enum,
    StringArray,
    IntArray,
    Object
};

const char* field_type_name(FieldType t);
bool        parse_field_type(const std::string& s, FieldType& out);

struct FieldSpec {
    FieldType                type       = FieldType::String;
    bool                     required   = false;
    bool                     nullable   = false;
    bool                     has_default = false;
    Json                     default_value;
    std::vector<std::string> enum_values;
    std::optional<size_t>    min_length;
    std::optional<size_t>    max_length;
    std::optional<double>    min_number;
    std::optional<double>    max_number;
    // Sub-properti rekursif untuk type == Object
    std::map<std::string, FieldSpec> properties;
};

// Bagian definisi template yang terikat ke mekanisme internal modules/memory
struct MemorySystemPolicy {
    MemoryLayer              layer             = MemoryLayer::Surface;
    bool                     searchable        = true;
    std::string              id_prefix         = "M-";
    std::string              storage_group     = "general";
    std::vector<std::string> allowed_statuses  = {"active", "superseded", "archived"};
    std::string              default_status    = "active";
    bool                     epistemic_enabled = true;
    EpistemicLevel           default_epistemic = EpistemicLevel::Observation;
    bool                     allow_extra_fields = false;
    std::vector<std::string> embed_fields;
    std::vector<std::string> search_index_fields;
};

struct RenderSpec {
    std::string item_template;
    std::map<std::string, std::string> epistemic_labels = {
        {"user_fact",   "Fakta User"},
        {"observation", "Observasi"},
        {"hypothesis",  "Hipotesis"}
    };
    std::string conflict_badge = " | !KONFLIK";
};

struct CompiledTemplate {
    std::string                      template_id;
    std::string                      parent_id;
    bool                             is_abstract = false;
    MemorySystemPolicy               policy;
    std::map<std::string, FieldSpec> metadata_fields;
    std::map<std::string, FieldSpec> llm_content_fields;
    RenderSpec                       render;
};

struct MaterializedInput {
    Json           metadata;
    Json           llm_content;
    EpistemicLevel resolved_epistemic = EpistemicLevel::None;
};

// =============================================================================
// HIERARCHICAL TEMPLATE REGISTRY
// Memuat, mengompilasi pewarisan (`extends`), memvalidasi, mengisi default,
// mengekstrak teks embedding & metadata pencarian, serta helper render opsional.
// =============================================================================
class TemplateRegistry {
public:
    TemplateRegistry() = default;

    // Muat definisi mentah dari teks JSON / file / direktori (bisa dipanggil berkali-kali
    // sebelum compile(), lalu panggil compile() untuk menyelesaikan hierarki extends).
    Result<void> add_definitions_from_json(const std::string& json_text);
    Result<void> add_definitions_from_file(const std::string& path);
    Result<void> add_definitions_from_directory(const std::string& dir_path);

    // Muat template bawaan LAM v2 (memory.root, atomic.*, episode)
    Result<void> load_builtin_lam_v2();

    // Resolusi pewarisan topologis + deteksi siklus + validasi referensi field
    Result<void> compile();

    void clear();
    bool is_compiled() const noexcept { return compiled_; }

    const CompiledTemplate* find(const std::string& template_id) const;
    std::vector<std::string> template_ids() const;
    std::vector<std::string> searchable_storage_groups() const;
    std::vector<std::string> all_storage_groups() const;

    // Validasi input user & materialisasi nilai default dari hierarki template.
    // Input boleh berbentuk {"metadata": {...}, "llm_content": {...}} (+ opsional "epistemic").
    // Input yang menyertakan blok "system" akan DITOLAK untuk melindungi zona sistem.
    Result<MaterializedInput> materialize_and_validate(const std::string& template_id,
                                                       const Json& input_payload) const;

    // Terapkan nilai default baru secara non-destruktif saat membaca record lama dari DB.
    void apply_missing_defaults(const std::string& template_id, MemoryRecord& record) const;

    // Ekstraksi teks input embedding berdasarkan policy.embed_fields
    std::string extract_embed_text(const std::string& template_id,
                                   const MemoryRecord& record) const;

    // Ekstraksi metadata pencarian minimal berdasarkan policy.search_index_fields + system core
    std::unordered_map<std::string, std::string> extract_search_metadata(
        const std::string& template_id,
        const MemoryRecord& record) const;

    // Helper opsional: render 1 record ke teks LLM (menggunakan blok "render" template)
    std::string render_record(const MemoryRecord& record) const;

    static std::string builtin_lam_v2_json();

private:
    struct RawTemplate {
        std::string id;
        std::string extends_id;
        bool        is_abstract = false;
        Json        raw_json;
    };

    std::map<std::string, RawTemplate>      raw_templates_;
    std::map<std::string, CompiledTemplate> compiled_templates_;
    bool                                    compiled_ = false;
};

} // namespace simulacrum::memory
