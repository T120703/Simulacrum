#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/common/status.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::memoria {

enum class FieldType : uint8_t { String, Int, Float, Bool, Enum, StringArray, IntArray, Object };
const char* field_type_name(FieldType type) noexcept;
bool parse_field_type(const std::string& text, FieldType& type) noexcept;

struct FieldSpec {
    FieldType type = FieldType::String;
    bool required = false;
    bool nullable = false;
    bool has_default = false;
    Json default_value;
    std::vector<std::string> enum_values;
    std::optional<size_t> min_length;
    std::optional<size_t> max_length;
    std::optional<double> min_number;
    std::optional<double> max_number;
    std::map<std::string, FieldSpec> properties;
};

struct SectorSpec {
    std::string sector_id;
    ResidencyTier residency = ResidencyTier::OnDemand;
    size_t ram_budget_bytes = 0;
    bool searchable = true;
    bool preload_on_open = false;
    bool lock_memory = false;
    std::string prompt_slot = "memory";
    int32_t slot_order = 50;
    std::string slot_header;
    WriteGuard default_write_guard = WriteGuard::Open;
    bool explicitly_declared = false;
};

struct MemorySystemPolicy {
    MemoryLayer layer = MemoryLayer::Surface;
    bool searchable = true;
    std::string id_prefix = "M-";
    std::string sector_id = "general";
    std::vector<std::string> allowed_statuses{"active", "superseded", "archived"};
    std::string default_status = "active";
    bool epistemic_enabled = true;
    EpistemicLevel default_epistemic = EpistemicLevel::Observation;
    bool allow_extra_fields = false;
    std::vector<std::string> embed_title_fields;
    std::vector<std::string> embed_fields;
    std::vector<std::string> search_index_fields;
};

struct RenderSpec {
    std::string compact_template;
    std::string full_template;
    std::string item_template;
    std::map<std::string, std::string> epistemic_labels{
        {"user_fact", "Fakta User"}, {"observation", "Observasi"}, {"hypothesis", "Hipotesis"}};
    std::string conflict_badge = " | !KONFLIK";
};

struct CompiledTemplate {
    std::string template_id;
    std::string parent_id;
    bool is_abstract = false;
    MemorySystemPolicy policy;
    std::map<std::string, FieldSpec> metadata_fields;
    std::map<std::string, FieldSpec> llm_content_fields;
    RenderSpec render;
};

struct MaterializedInput {
    Json metadata = Json::object();
    Json llm_content = Json::object();
    EpistemicLevel resolved_epistemic = EpistemicLevel::None;
};

struct ProjectedGovernance {
    std::string sector_id;
    ResidencyTier residency = ResidencyTier::OnDemand;
    ActivationMode activation = ActivationMode::Recall;
    PolicyEffect effect = PolicyEffect::Inform;
    WriteGuard write_guard = WriteGuard::Open;
    bool pinned = false;
    bool inject_to_llm = true;
    int32_t priority = 50;
    std::string scope = "topic";
    std::string topic_id;
    std::string lookup_key;
    std::vector<std::string> trigger_keys;
    std::vector<std::string> tags;
    std::vector<std::string> entities;
};

class SchemaRegistry {
public:
    SchemaRegistry() = default;
    Result<void> add_definitions_from_json(const std::string& json_text);
    Result<void> add_definitions_from_file(const std::string& path);
    Result<void> add_definitions_from_directory(const std::string& directory);
    Result<void> load_builtin_defaults();
    void register_sector_override(const SectorSpec& sector);
    Result<void> compile();
    void clear();
    bool is_compiled() const noexcept { return compiled_; }

    const CompiledTemplate* find_template(const std::string& id) const;
    const SectorSpec* find_sector(const std::string& id) const;
    std::vector<std::string> template_ids() const;
    std::vector<std::string> sector_ids() const;
    std::vector<std::string> searchable_sectors() const;
    std::vector<std::string> pinned_sectors() const;
    std::vector<std::string> ephemeral_sectors() const;

    Result<MaterializedInput> materialize_and_validate(const std::string& template_id,
                                                       const Json& input_payload) const;
    void apply_missing_defaults(const std::string& template_id, MemoryRecord& record) const;
    ProjectedGovernance project_governance(const std::string& template_id,
                                           const MemoryRecord& record) const;
    std::string extract_embed_title(const std::string& template_id, const MemoryRecord& record) const;
    std::string extract_embed_text(const std::string& template_id, const MemoryRecord& record) const;
    MetadataMap extract_search_metadata(const std::string& template_id, const MemoryRecord& record) const;
    std::string render_record(const MemoryRecord& record, RenderMode mode = RenderMode::Compact) const;
    std::string render_item(const MemoryRecord& record) const;

    static std::string builtin_default_json();

private:
    struct RawTemplate { std::string id; std::string extends_id; bool is_abstract = false; Json raw_json; };
    std::map<std::string, SectorSpec> raw_sectors_;
    std::map<std::string, SectorSpec> sector_overrides_;
    std::map<std::string, RawTemplate> raw_templates_;
    std::map<std::string, SectorSpec> compiled_sectors_;
    std::map<std::string, CompiledTemplate> compiled_templates_;
    bool compiled_ = false;
};

} // namespace simulacrum::memoria
