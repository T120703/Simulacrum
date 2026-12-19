#pragma once
#include "contextus/runtime.hpp"
#include "consilium/runtime/memoria_intent_retriever.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace simulacrum;
using namespace contextus;
namespace fs = std::filesystem;
namespace ci = consilium::intentio;

inline void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Temp {
    fs::path dir = fs::temp_directory_path() /
        ("contextus-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { require(fs::create_directory(dir), "temp directory"); }
    ~Temp() { std::error_code ec; fs::remove_all(dir, ec); }
};

inline memoria::MemoriaConfig test_config(const Temp& tmp) {
    const auto schema = tmp.dir / "schema.json";
    std::ofstream(schema) << R"({
      "version":2,
      "sectors":{"intent":{"residency":"on_demand","searchable":true},
                 "facts":{"residency":"on_demand","searchable":true}},
      "templates":{
        "chat.intent":{
          "memory_system":{"sector_id":"intent","id_prefix":"IA-","searchable":true,
            "embed_fields":["llm_content.text"],"search_index_fields":["metadata.intent_key"]},
          "fields":{"metadata":{
            "intent_key":{"type":"string","required":true},
            "intent_pack":{"type":"string","required":true},
            "intent_threshold":{"type":"float","required":true},
            "intent_metadata":{"type":"string","required":true}
          },"llm_content":{"text":{"type":"string","required":true}}},
          "render":{"compact":"{llm_content.text}"}},
        "fact":{
          "memory_system":{"sector_id":"facts","id_prefix":"FA-","searchable":true,
            "embed_fields":["llm_content.text"]},
          "fields":{"metadata":{},"llm_content":{"text":{"type":"string","required":true}}},
          "render":{"compact":"{llm_content.text}"}}
      }
    })";
    memoria::MemoriaConfig config;
    config.schema_paths = {schema.string()};
    config.sector_namespaces["intent"] = "intentio";
    return config;
}
