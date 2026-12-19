This file is a merged representation of the entire codebase, combined into a single document by Repomix.

# File Summary

## Purpose
This file contains a packed representation of the entire repository's contents.
It is designed to be easily consumable by AI systems for analysis, code review,
or other automated processes.

## File Format
The content is organized as follows:
1. This summary section
2. Repository information
3. Directory structure
4. Repository files (if enabled)
5. Multiple file entries, each consisting of:
  a. A header with the file path (## File: path/to/file)
  b. The full contents of the file in a code block

## Usage Guidelines
- This file should be treated as read-only. Any changes should be made to the
  original repository files, not this packed version.
- When processing this file, use the file path to distinguish
  between different files in the repository.
- Be aware that this file may contain sensitive information. Handle it with
  the same level of security as you would the original repository.

## Notes
- Some files may have been excluded based on .gitignore rules and Repomix's configuration
- Binary files are not included in this packed representation. Please refer to the Repository Structure section for a complete list of file paths, including binary files
- Files matching patterns in .gitignore are excluded
- Files matching default ignore patterns are excluded
- Files are sorted by Git change count (files with more changes are at the bottom)

# Directory Structure
```
docs/
  ROADMAP.md
include/
  consilium/
    consilium.hpp
    intentio.hpp
    voluntas.hpp
submodules/
  intentio/
    orchestration/
      intent-pipeline/
        include/
          consilium/
            intentio/
              pipeline/
                intent_pipeline.hpp
        src/
          intent_pipeline.cpp
        tests/
          test_intent_pipeline.cpp
        CMakeLists.txt
    primitives/
      intent-recognizer/
        include/
          consilium/
            intentio/
              recognizer/
                embedding_adapter.hpp
                intent_classifier.hpp
                intent_recognizer.hpp
                state_enricher.hpp
                text_preprocessor.hpp
        src/
          intent_classifier.cpp
          intent_recognizer.cpp
          state_enricher.cpp
          text_preprocessor.cpp
        tests/
          test_multi_filter.cpp
          test_recognizer.cpp
          test_staged_triggers.cpp
        CMakeLists.txt
      intentio-types/
        include/
          consilium/
            intentio/
              types/
                intent_definition.hpp
                intent_types.hpp
        src/
          intent_definition.cpp
        tests/
          test_intentio_types.cpp
        CMakeLists.txt
      intention-emitter/
        include/
          consilium/
            intentio/
              emitter/
                emit_config.hpp
                intention_emitter.hpp
                variable_alias.hpp
        src/
          emit_config.cpp
          intention_emitter.cpp
          variable_alias.cpp
        tests/
          test_intention_emitter.cpp
        CMakeLists.txt
    CMakeLists.txt
  orchestration/
    consilium-coordinator/
      include/
        consilium/
          coordinator/
            consilium_coordinator.hpp
      src/
        consilium_coordinator.cpp
      CMakeLists.txt
    machina-adapter/
      include/
        consilium/
          runtime/
            machina_embedding_adapter.hpp
      src/
        machina_embedding_adapter.cpp
      CMakeLists.txt
  voluntas/
    orchestration/
      voluntas-runtime/
        include/
          consilium/
            voluntas/
              voluntas_engine.hpp
        src/
          voluntas_engine.cpp
        tests/
          test_voluntas_runtime.cpp
        CMakeLists.txt
    primitives/
      agenda-store/
        include/
          consilium/
            voluntas/
              agenda_store.hpp
        src/
          agenda_store.cpp
        tests/
          test_agenda_store.cpp
        CMakeLists.txt
      voluntas-types/
        include/
          consilium/
            voluntas/
              voluntas_types.hpp
        tests/
          test_voluntas_types.cpp
        CMakeLists.txt
    CMakeLists.txt
tests/
  calibrate_consilium_embedding.cpp
  test_consilium_behavior.cpp
  test_consilium_e2e_loop.cpp
  test_consilium_facade.cpp
  test_consilium_live_embedding.cpp
  test_intentio_isolation.cpp
  test_voluntas_isolation.cpp
CMakeLists.txt
```

# Files

## File: docs/ROADMAP.md
```markdown
# ROADMAP — Modul `consilium` (`Simulacrum::Consilium`)

## Tujuan Arsitektur

`modules/consilium` menyediakan jalur reaktif/stateless `intentio`, jalur proaktif/stateful `voluntas`, dan coordinator tipis yang menghubungkan keduanya. `intentio` mengklasifikasikan intent lalu memancarkan niat terstruktur; ia tidak menulis ulang prompt dan tidak mengeksekusi tool/program. Semua proposal, termasuk `ActionRequest`, adalah data bagi caller/Voluntas.

Kontrak output `intentio` mempertahankan `sequence_order`, `source_clause`, `depends_on`, dan asosiasi `Sequence`, `Attention`, atau `Explicit`, sehingga prioritisasi di Voluntas tidak menghilangkan hubungan kausal antar-klausa.

## Progres

| Fase | Cakupan | Status | Gate |
|---|---|---|---|
| 0 | `intentio-types` dengan kontrak emission dan kerangka `voluntas` | Revisi Batch 1 | Tes types dan skeleton lulus |
| 1 | `intent-recognizer` + `intention-emitter` | Berikutnya | Unit test tanpa backend runtime dan eksekutor OS |
| 2 | `intent-pipeline`, coordinator, facade dan tes isolasi | Terjadwal | Semua tes integrasi lulus |
| 3 | Ekspansi Voluntas (agenda-store, decision-policy) | Terjadwal | Parity dan penjadwalan asosiasi lulus |
| 4 | Integrasi `cognitive-engine` dan `agent-app` | Terjadwal | Tes consumer lulus |
| 5 | Matrix build, sanitizer, docs, deprekasi `intent-engine` | Terjadwal | Gate final bersih |

## Invarian

1. `intentio` dan `voluntas` tidak saling include/link; coordinator adalah penghubung.
2. Tidak ada ketergantungan ke `runtime-engine`, `machina`, `llama.cpp`, atau SQLite pada fondasi ini. Caller memasok implementasi abstrak `EmbeddingAdapter`.
3. DAG Opsi B: Level 0 `intentio-types`; Level 1 sejajar `intent-recognizer` dan `intention-emitter`, masing-masing bergantung hanya pada types; Level 2 `intent-pipeline`.
4. Tidak ada executor aksi atau injector prompt. `phase_5_emit` mengatur aturan emission, termasuk proposal `ActionRequest`, bukan menjalankan aksi.
5. `VoluntasSkeleton` menyimpan `sequence_order` dan `depends_on`; prioritas tidak boleh menghapus metadata kausal.
6. Gate build: C++17, `-Wall -Wextra -Wpedantic -Werror`, CTest lulus, dan `git diff --check` bersih.

## Batches

- **Batch 1 (revisi):** fondasi, kontrak `EmittedIntention`/`IntentionAssociation`/`EmissionBatch`, fase JSON v5 `phase_5_emit`, dan skeleton Voluntas.
- **Batch 2:** recognizer tanpa `RuntimeEmbeddingAdapter` dan `intention-emitter` dengan alias, emission per klausa, serta asosiasi berurutan.
- **Batch 3:** pipeline, coordinator, facade, dan tes integrasi/isolasi.
```

## File: include/consilium/consilium.hpp
```cpp
#pragma once
#ifndef CONSILIUM_HAS_INTENTIO
#define CONSILIUM_HAS_INTENTIO 1
#endif
#ifndef CONSILIUM_HAS_VOLUNTAS
#define CONSILIUM_HAS_VOLUNTAS 1
#endif
#ifndef CONSILIUM_HAS_COORDINATOR
#define CONSILIUM_HAS_COORDINATOR 1
#endif
#if CONSILIUM_HAS_INTENTIO
#include "consilium/intentio.hpp"
#endif
#if CONSILIUM_HAS_VOLUNTAS
#include "consilium/voluntas.hpp"
#endif
#if CONSILIUM_HAS_COORDINATOR
#include "consilium/coordinator/consilium_coordinator.hpp"
#endif
```

## File: include/consilium/intentio.hpp
```cpp
#pragma once
#ifndef CONSILIUM_INTENTIO_HAS_RECOGNIZER
#define CONSILIUM_INTENTIO_HAS_RECOGNIZER 1
#endif
#ifndef CONSILIUM_INTENTIO_HAS_EMITTER
#define CONSILIUM_INTENTIO_HAS_EMITTER 1
#endif
#ifndef CONSILIUM_INTENTIO_HAS_PIPELINE
#define CONSILIUM_INTENTIO_HAS_PIPELINE 1
#endif
#include "consilium/intentio/types/intent_types.hpp"
#include "consilium/intentio/types/intent_definition.hpp"
#if CONSILIUM_INTENTIO_HAS_RECOGNIZER
#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include "consilium/intentio/recognizer/text_preprocessor.hpp"
#include "consilium/intentio/recognizer/intent_classifier.hpp"
#include "consilium/intentio/recognizer/state_enricher.hpp"
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#endif
#if CONSILIUM_INTENTIO_HAS_EMITTER
#include "consilium/intentio/emitter/variable_alias.hpp"
#include "consilium/intentio/emitter/intention_emitter.hpp"
#include "consilium/intentio/emitter/emit_config.hpp"
#endif
#if CONSILIUM_INTENTIO_HAS_PIPELINE
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#endif
```

## File: include/consilium/voluntas.hpp
```cpp
#pragma once
#include "consilium/voluntas/voluntas_types.hpp"
#include "consilium/voluntas/agenda_store.hpp"
#include "consilium/voluntas/voluntas_engine.hpp"
```

## File: submodules/intentio/orchestration/intent-pipeline/include/consilium/intentio/pipeline/intent_pipeline.hpp
```cpp
#pragma once
#include "consilium/intentio/emitter/emit_config.hpp"
#include "consilium/intentio/emitter/intention_emitter.hpp"
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include <memory>
#include <string>
namespace simulacrum::consilium::intentio {
struct PipelineDefinitions { std::shared_ptr<const IntentDefinitionSet> intents; EmitPhaseConfig emit; };
PipelineDefinitions parse_pipeline_definitions(const std::string&);
PipelineDefinitions load_pipeline_definitions_from_json(const std::string&);
struct PipelineResult {
 std::string user_input; IntentResult intent; EmissionBatch emission; SystemState state;
 bool ok()const{return intent.ok();} bool has_intentions()const{return !emission.empty();}
};
class IntentPipeline {
public:
 IntentPipeline(EmbeddingAdapter::Ptr,PipelineDefinitions);
 IntentPipeline(EmbeddingAdapter::Ptr,std::shared_ptr<const IntentDefinitionSet>);
 bool build_prototypes(std::string* e=nullptr){return recognizer_.build_prototypes(e);}
 bool save_prototypes(const std::string&p)const{return recognizer_.save_prototypes(p);}
 bool load_prototypes(const std::string&p){return recognizer_.load_prototypes(p);}
 PipelineResult process(const IntentQuery&);
 IntentRecognizer& recognizer(){return recognizer_;} IntentionEmitter& emitter(){return emitter_;} VariableAliasRegistry& aliases(){return *aliases_;}
 const IntentRecognizer& recognizer()const{return recognizer_;} const IntentionEmitter& emitter()const{return emitter_;}
 const IntentDefinitionSet& definitions()const{return *defs_.intents;}
 const PipelineDefinitions& pipeline_definitions()const{return defs_;}
private:
 PipelineDefinitions defs_; VariableAliasRegistry::Ptr aliases_; IntentRecognizer recognizer_; IntentionEmitter emitter_;
 void initialize_wiring();
};
}
```

## File: submodules/intentio/orchestration/intent-pipeline/src/intent_pipeline.cpp
```cpp
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
PipelineDefinitions parse_pipeline_definitions(const std::string& text){PipelineDefinitions out;out.intents=std::make_shared<IntentDefinitionSet>(parse_definitions(text,DefinitionParseOptions{true}));auto j=nlohmann::json::parse(text);if(!j.is_object())throw std::runtime_error("root must be object");if(j.contains("phase_5_emit"))out.emit=parse_emit_phase_json(j["phase_5_emit"].dump(),out.intents.get());return out;}
PipelineDefinitions load_pipeline_definitions_from_json(const std::string& path){std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("cannot open pipeline definitions: "+path);std::ostringstream s;s<<f.rdbuf();try{return parse_pipeline_definitions(s.str());}catch(const std::exception&e){throw std::runtime_error(path+": "+e.what());}}
IntentPipeline::IntentPipeline(EmbeddingAdapter::Ptr adapter,PipelineDefinitions d):defs_(std::move(d)),aliases_(std::make_shared<VariableAliasRegistry>()),recognizer_(std::move(adapter),defs_.intents){if(!defs_.intents)throw std::invalid_argument("IntentDefinitionSet cannot be null");initialize_wiring();}
IntentPipeline::IntentPipeline(EmbeddingAdapter::Ptr adapter,std::shared_ptr<const IntentDefinitionSet>d):defs_{std::move(d),{}},aliases_(std::make_shared<VariableAliasRegistry>()),recognizer_(std::move(adapter),defs_.intents){if(!defs_.intents)throw std::invalid_argument("IntentDefinitionSet cannot be null");initialize_wiring();}
void IntentPipeline::initialize_wiring(){emitter_.set_aliases(aliases_);configure_emitter_from_config(emitter_,defs_.emit);}
PipelineResult IntentPipeline::process(const IntentQuery&q){PipelineResult r;r.user_input=q.text;r.intent=recognizer_.process(q);r.emission=emitter_.emit(r.intent);r.state=r.emission.state;return r;}
}
```

## File: submodules/intentio/orchestration/intent-pipeline/tests/test_intent_pipeline.cpp
```cpp
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
using namespace simulacrum::consilium::intentio;
namespace {void require(bool b,const std::string&m){if(!b)throw std::runtime_error(m);}class Adapter:public EmbeddingAdapter{public:bool initialize(const std::string&)override{return true;}bool ready()const override{return true;}int dimension()const override{return 3;}std::string identity_fingerprint()const override{return "pipeline-test";}std::vector<float> embed(const std::string&t)override{std::vector<float>v(3);if(t.find("pause")!=std::string::npos||t.find("tunda")!=std::string::npos)v[0]=1;else if(t.find("debug")!=std::string::npos||t.find("code")!=std::string::npos)v[1]=1;else v[2]=1;return v;}};}
int main(){try{const std::string doc=R"({"version":5,"phase_0_preprocess":{"clause_split":{"enabled":true,"delimiters":[",","?"],"connectors":["lalu","dan"]}},"phase_1_classify":{"defaults":{"threshold":0.4,"top_k":3},"calibration":{"centering":false},"clause_attention":{"enabled":true,"temperature":0.25,"self_weight":0.7,"min_similarity":0.1},"intents":[{"key":"pause","examples":["pause task"]},{"key":"code","examples":["debug code"]},{"key":"summary","examples":["summary now"]}]},"phase_5_emit":{"rules":[{"name":"do_pause","kind":"directive","scope":"per_clause","directive":"pause","conditions":[{"source":"intent","key":"pause","op":"active"}]},{"name":"inspect","kind":"action_request","scope":"per_clause","target":"read","args":["{state.file|main.cpp}"],"depends_on_previous_clause":true,"conditions":[{"source":"intent","key":"code","op":"active"}]},{"name":"reply","kind":"reply","scope":"per_clause","depends_on_rules":["inspect"],"conditions":[{"source":"intent","key":"summary","op":"active"}]}]}})";auto defs=parse_pipeline_definitions(doc);auto adapter=std::make_shared<Adapter>();adapter->initialize("");IntentPipeline pipe(adapter,std::move(defs));require(pipe.build_prototypes(),"prototypes");IntentQuery q;q.text="pause task, lalu debug code, dan summary now?";q.state.set("file","engine.cpp");auto result=pipe.process(q);require(result.ok()&&result.emission.intentions.size()==3,"pipeline emitted 3");auto&a=result.emission.intentions[0];auto&b=result.emission.intentions[1];auto&c=result.emission.intentions[2];require(a.kind==EmittedKind::Directive&&a.sequence_order==0,"sequence directive");require(b.kind==EmittedKind::ActionRequest&&b.args[0]=="engine.cpp"&&b.depends_on==std::vector<std::string>{a.emitted_id},"action and causal sequence");require(c.kind==EmittedKind::Reply&&c.depends_on==std::vector<std::string>{b.emitted_id},"explicit rule dependency");auto throws=[](const std::string&s){try{parse_pipeline_definitions(s);return false;}catch(...){return true;}};require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"x","examples":["x"]}]},"phase_5_emit":{"rules":[{"name":"x","conditions":[{"source":"intent","key":"ghost","op":"active"}]}]}})"),"unknown intent ref rejected");require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"x","examples":["x"]}]},"phase_7_unknown":{}})"),"unknown phase rejected");std::cout<<"[PASS] consilium_intentio_pipeline_tests\n";}catch(const std::exception&e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}return 0;}
```

## File: submodules/intentio/orchestration/intent-pipeline/CMakeLists.txt
```
add_library(consilium-intentio-pipeline STATIC
    src/intent_pipeline.cpp
    include/consilium/intentio/pipeline/intent_pipeline.hpp)
add_library(Simulacrum::Consilium::Intentio::Pipeline ALIAS consilium-intentio-pipeline)
target_include_directories(consilium-intentio-pipeline PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-intentio-pipeline
    PUBLIC Simulacrum::Consilium::Intentio::Recognizer Simulacrum::Consilium::Intentio::Emitter
    PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(consilium-intentio-pipeline PUBLIC cxx_std_17)
set_target_properties(consilium-intentio-pipeline PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-intentio-pipeline PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_intentio_pipeline_tests tests/test_intent_pipeline.cpp)
    target_link_libraries(consilium_intentio_pipeline_tests PRIVATE Simulacrum::Consilium::Intentio::Pipeline)
    target_compile_features(consilium_intentio_pipeline_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intentio_pipeline_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_intentio_pipeline_tests COMMAND consilium_intentio_pipeline_tests)
endif()
```

## File: submodules/intentio/primitives/intent-recognizer/include/consilium/intentio/recognizer/embedding_adapter.hpp
```cpp
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
namespace simulacrum::consilium::intentio {
// Caller-owned, backend-neutral embedding contract; mocks may implement this interface.
class EmbeddingAdapter {
public:
    using Ptr = std::shared_ptr<EmbeddingAdapter>;
    virtual ~EmbeddingAdapter() = default;
    virtual bool initialize(const std::string& config_path) = 0;
    virtual bool ready() const = 0;
    virtual int dimension() const = 0;
    virtual std::string identity_fingerprint() const = 0;
    virtual std::vector<float> embed(const std::string& text) = 0;
    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) {
        std::vector<std::vector<float>> out;
        out.reserve(texts.size());
        for (const auto& text : texts) out.push_back(embed(text));
        return out;
    }
};

class CallbackEmbeddingAdapter final : public EmbeddingAdapter {
public:
    using EmbedFn = std::function<std::vector<float>(const std::string&)>;
    using BatchEmbedFn = std::function<std::vector<std::vector<float>>(const std::vector<std::string>&)>;
    CallbackEmbeddingAdapter() = default;
    CallbackEmbeddingAdapter(int dimension, std::string fingerprint, EmbedFn embed_fn, BatchEmbedFn batch_fn = {}) {
        configure(dimension, std::move(fingerprint), std::move(embed_fn), std::move(batch_fn));
    }
    void configure(int dimension, std::string fingerprint, EmbedFn embed_fn, BatchEmbedFn batch_fn = {}) {
        dimension_ = dimension;
        fingerprint_ = std::move(fingerprint);
        embed_fn_ = std::move(embed_fn);
        batch_fn_ = std::move(batch_fn);
        ready_ = dimension_ > 0 && static_cast<bool>(embed_fn_);
    }
    bool initialize(const std::string&) override { ready_ = dimension_ > 0 && static_cast<bool>(embed_fn_); return ready_; }
    bool ready() const override { return ready_; }
    int dimension() const override { return ready_ ? dimension_ : 0; }
    std::string identity_fingerprint() const override { return ready_ ? fingerprint_ : std::string{}; }
    std::vector<float> embed(const std::string& text) override {
        return ready_ && !text.empty() && embed_fn_ ? embed_fn_(text) : std::vector<float>{};
    }
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override {
        if (!ready_ || texts.empty()) return {};
        return batch_fn_ ? batch_fn_(texts) : EmbeddingAdapter::embed_batch(texts);
    }
private:
    int dimension_ = 0;
    std::string fingerprint_;
    EmbedFn embed_fn_;
    BatchEmbedFn batch_fn_;
    bool ready_ = false;
};
}
```

## File: submodules/intentio/primitives/intent-recognizer/include/consilium/intentio/recognizer/intent_classifier.hpp
```cpp
#pragma once
#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include "consilium/intentio/types/intent_definition.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
namespace simulacrum::consilium::intentio {
class IntentClassifier {
public:
    struct ClassificationOutput {
        std::vector<IntentMatch> matches;
        std::unordered_map<std::string,std::vector<float>> per_clause_scores;
        std::unordered_map<std::string,std::vector<float>> per_clause_raw_scores;
        std::vector<std::vector<ClauseAttentionLink>> clause_attentions;
    };
    IntentClassifier(EmbeddingAdapter::Ptr, std::shared_ptr<const IntentDefinitionSet>);
    bool build_prototypes(std::string* error_out = nullptr);
    std::vector<IntentMatch> classify(const std::string&, int top_k) const;
    ClassificationOutput classify_clauses(const std::vector<ClauseInfo>&, int top_k) const;
    bool has_prototypes() const { return !prototypes_.empty(); }
    size_t prototype_count() const { return prototypes_.size(); }
    bool save_prototypes(const std::string&) const;
    bool load_prototypes(const std::string&);
    const IntentDefinitionSet& definitions() const { return *defs_; }
private:
    EmbeddingAdapter::Ptr adapter_;
    std::shared_ptr<const IntentDefinitionSet> defs_;
    std::unordered_map<std::string,std::vector<float>> prototypes_, centered_prototypes_, negative_prototypes_;
    std::vector<float> center_vector_;
    static float cosine(const std::vector<float>&, const std::vector<float>&);
};
}
```

## File: submodules/intentio/primitives/intent-recognizer/include/consilium/intentio/recognizer/intent_recognizer.hpp
```cpp
#pragma once
#include "consilium/intentio/recognizer/intent_classifier.hpp"
#include "consilium/intentio/recognizer/state_enricher.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
namespace simulacrum::consilium::intentio {
class IntentRecognizer {
public:
    IntentRecognizer(EmbeddingAdapter::Ptr, std::shared_ptr<const IntentDefinitionSet>);
    bool build_prototypes(std::string* error_out = nullptr);
    bool save_prototypes(const std::string&) const;
    bool load_prototypes(const std::string&);
    IntentResult process(const IntentQuery&);
    void set_enabled(bool value) { enabled_.store(value,std::memory_order_release); }
    bool enabled() const { return enabled_.load(std::memory_order_acquire); }
    void set_top_k(int value) { top_k_.store(value,std::memory_order_release); }
    IntentClassifier& classifier() { return *classifier_; }
    StateEnricher& enricher() { return *enricher_; }
    IntentResult last_result() const;
private:
    EmbeddingAdapter::Ptr adapter_;
    std::shared_ptr<const IntentDefinitionSet> defs_;
    std::shared_ptr<IntentClassifier> classifier_;
    std::shared_ptr<StateEnricher> enricher_;
    std::atomic<int> top_k_{3};
    std::atomic<bool> enabled_{true};
    mutable std::mutex last_mutex_;
    IntentResult last_;
};
}
```

## File: submodules/intentio/primitives/intent-recognizer/include/consilium/intentio/recognizer/state_enricher.hpp
```cpp
#pragma once
#include "consilium/intentio/types/intent_definition.hpp"
#include "consilium/intentio/types/intent_types.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace simulacrum::consilium::intentio {
class StateEnricher {
public:
    using EnrichFn = std::function<void(const std::vector<IntentMatch>&,const SystemState&,SystemState&)>;
    explicit StateEnricher(std::shared_ptr<const IntentDefinitionSet>);
    void set_default_enabled(bool value) { default_enabled_ = value; }
    void set_enricher(EnrichFn fn) { custom_ = std::move(fn); }
    SystemState enrich(const std::vector<IntentMatch>&, const SystemState&) const;
private:
    std::shared_ptr<const IntentDefinitionSet> defs_;
    bool default_enabled_ = true;
    EnrichFn custom_;
    static std::string expand(const std::string&, const IntentMatch&, const SystemState&);
};
}
```

## File: submodules/intentio/primitives/intent-recognizer/include/consilium/intentio/recognizer/text_preprocessor.hpp
```cpp
#pragma once
#include "consilium/intentio/types/intent_types.hpp"
#include <string>
#include <vector>
namespace simulacrum::consilium::intentio {
class TextPreprocessor {
public:
    explicit TextPreprocessor(const PreprocessingConfig& cfg);
    std::vector<ClauseInfo> process(const std::string& text) const;
private:
    PreprocessingConfig cfg_;
};
}
```

## File: submodules/intentio/primitives/intent-recognizer/src/intent_classifier.cpp
```cpp
#include "consilium/intentio/recognizer/intent_classifier.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::consilium::intentio {

namespace {
constexpr uint32_t kProtoMagic   = 0x534D4950u; // "SMIP"
constexpr uint32_t kProtoVersion = 4;
constexpr uint32_t kMaxIntents   = 100000;
constexpr uint32_t kMaxKeyLen    = 4096;
constexpr uint32_t kMaxDim       = 65536;

std::string with_prefix(const std::string& pattern, const std::string& text) {
    if (pattern.empty()) return text;
    std::string out = pattern;
    const std::string token = "{text}";
    size_t pos = 0;
    bool replaced = false;
    while ((pos = out.find(token, pos)) != std::string::npos) {
        out.replace(pos, token.size(), text);
        pos += text.size();
        replaced = true;
    }
    return replaced ? out : pattern + text;
}

std::vector<std::string> prefix_batch(const std::string& prefix, const std::vector<std::string>& texts) {
    std::vector<std::string> out;
    out.reserve(texts.size());
    for (const auto& text : texts) out.push_back(with_prefix(prefix, text));
    return out;
}

std::vector<float> mrl_vector(const std::vector<float>& values, int dimension) {
    if (values.empty()) return {};
    if (dimension <= 0) return values;
    const size_t target = static_cast<size_t>(dimension);
    if (target > values.size()) return {};
    std::vector<float> out(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(target));
    double norm_sq = 0.0;
    for (float value : out) {
        if (!std::isfinite(value)) return {};
        norm_sq += static_cast<double>(value) * value;
    }
    if (norm_sq <= 1e-24) return {};
    const float inv_norm = static_cast<float>(1.0 / std::sqrt(norm_sq));
    for (float& value : out) value *= inv_norm;
    return out;
}

int expected_dimension(const EmbeddingAdapter& adapter, const CalibrationConfig& calibration) {
    const int raw = adapter.dimension();
    if (calibration.mrl_dimension > 0 && raw > 0 && calibration.mrl_dimension <= raw)
        return calibration.mrl_dimension;
    return raw;
}

void write_u32(std::ostream& o, uint32_t v) {
    o.write(reinterpret_cast<const char*>(&v), sizeof(v));
}
bool read_u32(std::istream& i, uint32_t& v) {
    i.read(reinterpret_cast<char*>(&v), sizeof(v));
    return static_cast<bool>(i);
}
void write_str(std::ostream& o, const std::string& s) {
    write_u32(o, static_cast<uint32_t>(s.size()));
    o.write(s.data(), static_cast<std::streamsize>(s.size()));
}
bool read_str(std::istream& i, std::string& s, uint32_t max_len) {
    uint32_t len = 0;
    if (!read_u32(i, len) || len > max_len) return false;
    s.resize(len);
    if (len > 0) i.read(&s[0], len);
    return static_cast<bool>(i);
}

uint64_t definitions_fingerprint(const IntentDefinitionSet& defs) {
    uint64_t hash = 14695981039346656037ull;
    auto add_bytes = [&hash](const std::string& s) {
        for (unsigned char c : s) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0xffu;
        hash *= 1099511628211ull;
    };
    add_bytes(defs.calibration.centering ? "c1" : "c0");
    add_bytes(defs.calibration.example_prefix);
    add_bytes(defs.calibration.query_prefix);
    add_bytes(std::to_string(defs.calibration.mrl_dimension));
    for (const auto& b : defs.calibration.background_examples) add_bytes(b);
    for (const auto& def : defs.intents) {
        if (!def.has_text()) continue;
        add_bytes(def.key);
        for (const auto& ex : def.examples) add_bytes(ex);
        add_bytes("--neg--");
        for (const auto& neg : def.negative_examples) add_bytes(neg);
    }
    return hash;
}

std::vector<float> average_and_normalize(const std::vector<std::vector<float>>& vecs, int mrl_dimension) {
    std::vector<float> proto;
    size_t valid = 0;
    for (const auto& raw : vecs) {
        const auto e = mrl_vector(raw, mrl_dimension);
        if (e.empty()) continue;
        if (proto.empty()) proto.assign(e.size(), 0.0f);
        if (e.size() != proto.size()) continue;
        for (size_t i = 0; i < e.size(); ++i) proto[i] += e[i];
        ++valid;
    }
    if (valid == 0 || proto.empty()) return {};
    float norm = 0.0f;
    for (float& v : proto) { v /= static_cast<float>(valid); norm += v * v; }
    norm = std::sqrt(norm);
    if (norm <= 1e-10f) return {};
    for (float& v : proto) v /= norm;
    return proto;
}

std::vector<float> subtract_and_normalize(const std::vector<float>& v,
                                          const std::vector<float>& center) {
    if (center.empty() || v.size() != center.size()) return v;
    std::vector<float> out(v.size());
    float norm = 0.0f;
    for (size_t i = 0; i < v.size(); ++i) {
        out[i] = v[i] - center[i];
        norm += out[i] * out[i];
    }
    norm = std::sqrt(norm);
    if (norm <= 1e-6f) return v;
    for (float& x : out) x /= norm;
    return out;
}
} // namespace

IntentClassifier::IntentClassifier(EmbeddingAdapter::Ptr adapter,
                                   std::shared_ptr<const IntentDefinitionSet> defs)
    : adapter_(std::move(adapter)), defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
}

bool IntentClassifier::build_prototypes(std::string* error_out) {
    prototypes_.clear();
    centered_prototypes_.clear();
    negative_prototypes_.clear();
    center_vector_.clear();

    size_t text_intents = 0;
    for (const auto& def : defs_->intents)
        if (def.has_text()) ++text_intents;
    if (text_intents == 0) return true; // state-only: tidak butuh adapter

    if (!adapter_ || !adapter_->ready()) {
        if (error_out) *error_out = "embedding adapter belum siap";
        return false;
    }

    const int mrl_dimension = defs_->calibration.mrl_dimension;
    if (mrl_dimension > 0 && adapter_->dimension() > 0 && mrl_dimension > adapter_->dimension()) {
        if (error_out) *error_out = "mrl_dimension melebihi dimensi adapter";
        return false;
    }

    size_t built = 0;
    for (const auto& def : defs_->intents) {
        if (!def.has_text()) continue;
        const auto example_inputs = prefix_batch(defs_->calibration.example_prefix, def.examples);
        auto embeddings = adapter_->embed_batch(example_inputs);
        auto proto = average_and_normalize(embeddings, mrl_dimension);
        if (proto.empty()) continue;
        prototypes_[def.key] = std::move(proto);
        ++built;

        if (!def.negative_examples.empty()) {
            auto neg_embs = adapter_->embed_batch(prefix_batch(defs_->calibration.example_prefix, def.negative_examples));
            auto neg_proto = average_and_normalize(neg_embs, mrl_dimension);
            if (!neg_proto.empty()) negative_prototypes_[def.key] = std::move(neg_proto);
        }
    }

    if (built == 0) {
        if (error_out) *error_out = "semua prototype gagal dibangun (embedding gagal?)";
        return false;
    }
    if (built < text_intents && error_out) {
        *error_out = "sebagian prototype gagal: " + std::to_string(built) + "/" +
                     std::to_string(text_intents);
    }

    if (defs_->calibration.centering) {
        std::vector<std::vector<float>> mu_pool;
        for (const auto& [k, p] : prototypes_) { (void)k; mu_pool.push_back(p); }
        if (!defs_->calibration.background_examples.empty()) {
            auto bg_embs = adapter_->embed_batch(prefix_batch(defs_->calibration.example_prefix, defs_->calibration.background_examples));
            for (const auto& b : bg_embs) {
                auto truncated = mrl_vector(b, mrl_dimension);
                if (!truncated.empty()) mu_pool.push_back(std::move(truncated));
            }
        }
        if (mu_pool.size() >= 2 && !mu_pool[0].empty()) {
            const size_t dim = mu_pool[0].size();
            std::vector<float> mu(dim, 0.0f);
            size_t cnt = 0;
            for (const auto& v : mu_pool) {
                if (v.size() != dim) continue;
                for (size_t i = 0; i < dim; ++i) mu[i] += v[i];
                ++cnt;
            }
            if (cnt >= 2) {
                for (float& x : mu) x /= static_cast<float>(cnt);
                center_vector_ = std::move(mu);
            }
        }
        for (const auto& [k, p] : prototypes_) {
            centered_prototypes_[k] = subtract_and_normalize(p, center_vector_);
        }
        for (auto& [k, np] : negative_prototypes_) {
            np = subtract_and_normalize(np, center_vector_);
        }
    }

    return true;
}

std::vector<IntentMatch> IntentClassifier::classify(const std::string& text, int top_k) const {
    if (text.empty()) return {};
    ClauseInfo c;
    c.index = 0;
    c.raw_text = text;
    c.clean_text = text;
    c.is_full_text = true;
    return classify_clauses({c}, top_k).matches;
}

IntentClassifier::ClassificationOutput IntentClassifier::classify_clauses(
        const std::vector<ClauseInfo>& clauses, int top_k) const {
    ClassificationOutput out;
    if (clauses.empty() || prototypes_.empty() || !adapter_ || !adapter_->ready()) return out;

    std::vector<std::string> texts;
    texts.reserve(clauses.size());
    for (const auto& c : clauses) {
        texts.push_back(with_prefix(defs_->calibration.query_prefix,
                                    c.clean_text.empty() ? c.raw_text : c.clean_text));
    }
    auto raw_embeddings = adapter_->embed_batch(texts);
    if (raw_embeddings.size() != texts.size()) return out;

    bool any_valid = false;
    std::vector<std::vector<float>> embeddings(raw_embeddings.size());
    std::vector<std::vector<float>> centered_queries(raw_embeddings.size());
    for (size_t i = 0; i < raw_embeddings.size(); ++i) {
        embeddings[i] = mrl_vector(raw_embeddings[i], defs_->calibration.mrl_dimension);
        if (!embeddings[i].empty()) {
            any_valid = true;
            centered_queries[i] = subtract_and_normalize(embeddings[i], center_vector_);
        }
    }
    if (!any_valid) return out;

    const bool use_center = !center_vector_.empty();

    // [Attention Antar-Klausa] Hanya antar-unit klausa (bukan full_text gabungan)
    out.clause_attentions.resize(clauses.size());
    std::vector<std::vector<float>> attended_queries(embeddings.size());
    for (size_t i = 0; i < embeddings.size(); ++i) {
        attended_queries[i] = use_center ? centered_queries[i] : embeddings[i];
    }

    if (defs_->clause_attention.enabled) {
        std::vector<size_t> unit_indices;
        unit_indices.reserve(clauses.size());
        const bool skip_full = (clauses.size() > 1 && clauses[0].is_full_text);
        for (size_t i = 0; i < clauses.size(); ++i) {
            if (skip_full && i == 0) continue;
            if (!attended_queries[i].empty()) unit_indices.push_back(i);
        }
        if (unit_indices.size() >= 2) {
            const auto& acfg = defs_->clause_attention;
            std::vector<std::vector<float>> next_queries = attended_queries;
            for (size_t a : unit_indices) {
                struct Cand { size_t b; float sim; float exp_w; };
                std::vector<Cand> cands;
                float max_sim = -2.0f;
                for (size_t b : unit_indices) {
                    if (a == b) continue;
                    const float sim = cosine(attended_queries[a], attended_queries[b]);
                    if (sim >= acfg.min_similarity) {
                        cands.push_back({b, sim, 0.0f});
                        if (sim > max_sim) max_sim = sim;
                    }
                }
                if (cands.empty()) continue;
                float sum_exp = 0.0f;
                for (auto& c : cands) {
                    c.exp_w = std::exp((c.sim - max_sim) / acfg.temperature);
                    sum_exp += c.exp_w;
                }
                if (sum_exp <= 1e-12f) continue;
                const size_t dim = attended_queries[a].size();
                std::vector<float> mixed(dim, 0.0f);
                const float w_self  = acfg.self_weight;
                const float w_other = 1.0f - w_self;
                for (size_t d = 0; d < dim; ++d) mixed[d] = w_self * attended_queries[a][d];
                for (const auto& c : cands) {
                    const float w = c.exp_w / sum_exp;
                    out.clause_attentions[a].push_back({clauses[c.b].index, c.sim, w});
                    for (size_t d = 0; d < dim; ++d) {
                        mixed[d] += (w_other * w) * attended_queries[c.b][d];
                    }
                }
                float norm = 0.0f;
                for (float x : mixed) norm += x * x;
                norm = std::sqrt(norm);
                if (norm > 1e-10f) {
                    for (float& x : mixed) x /= norm;
                    next_queries[a] = std::move(mixed);
                }
            }
            attended_queries = std::move(next_queries);
        }
    }

    for (const auto& def : defs_->intents) {
        if (!def.has_text()) continue;
        auto it = prototypes_.find(def.key);
        if (it == prototypes_.end()) continue;
        auto cit = use_center ? centered_prototypes_.find(def.key) : prototypes_.end();
        const auto& pos_vec = (use_center && cit != centered_prototypes_.end())
                                  ? cit->second
                                  : it->second;
        auto nit = negative_prototypes_.find(def.key);

        std::vector<float> cscores(clauses.size(), 0.0f);
        std::vector<float> rscores(clauses.size(), 0.0f);
        float best_cal = -2.0f;
        float best_raw = 0.0f;
        int   best_idx = -1;

        for (size_t c = 0; c < clauses.size(); ++c) {
            if (embeddings[c].empty()) continue;
            const float raw_s = cosine(embeddings[c], it->second);
            const float pos_s = (use_center || defs_->clause_attention.enabled)
                                    ? cosine(attended_queries[c], pos_vec)
                                    : raw_s;
            const float neg_s = (nit != negative_prototypes_.end())
                                    ? std::max(0.0f, cosine(attended_queries[c], nit->second))
                                    : 0.0f;
            const float cal_s = pos_s - neg_s;
            cscores[c] = cal_s;
            rscores[c] = raw_s;
            if (best_idx < 0 || cal_s > best_cal + 1e-5f ||
                (std::abs(cal_s - best_cal) <= 1e-5f && !clauses[c].is_full_text && clauses[best_idx].is_full_text)) {
                best_cal = cal_s;
                best_raw = raw_s;
                best_idx = static_cast<int>(c);
            }
        }
        if (best_idx < 0) continue;

        IntentMatch m;
        m.key            = def.key;
        m.raw_score      = best_raw;
        m.base_score     = best_cal;
        m.score          = best_cal;
        m.threshold      = def.threshold;
        m.accepted       = m.score >= def.threshold;
        m.source         = IntentSource::Text;
        m.role           = def.role;
        m.matched_clause = static_cast<int>(clauses[best_idx].index);
        m.metadata       = def.metadata;
        out.per_clause_scores[def.key]     = std::move(cscores);
        out.per_clause_raw_scores[def.key] = std::move(rscores);
        out.matches.push_back(std::move(m));
    }

    std::sort(out.matches.begin(), out.matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    if (top_k > 0 && static_cast<int>(out.matches.size()) > top_k) out.matches.resize(top_k);
    return out;
}

float IntentClassifier::cosine(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return 0.0f;
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    const float denom = std::sqrt(na) * std::sqrt(nb);
    return denom > 1e-12f ? dot / denom : 0.0f;
}

// =============================================================================
// PERSISTENSI — fingerprint identitas embedding wajib cocok
// =============================================================================
bool IntentClassifier::save_prototypes(const std::string& path) const {
    if (!adapter_ || !adapter_->ready()) return false;

    const auto suffix = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path target_path(path);
    const std::filesystem::path temp_path(path + ".tmp." + suffix);

    std::error_code ec;
    if (!target_path.parent_path().empty()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
        if (ec) return false;
    }

    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    write_u32(out, kProtoMagic);
    write_u32(out, kProtoVersion);
    write_str(out, adapter_->identity_fingerprint());
    const uint64_t defs_hash = definitions_fingerprint(*defs_);
    out.write(reinterpret_cast<const char*>(&defs_hash), sizeof(defs_hash));

    auto write_vec_map = [&](const std::unordered_map<std::string, std::vector<float>>& mp) {
        write_u32(out, static_cast<uint32_t>(mp.size()));
        for (const auto& [key, proto] : mp) {
            write_str(out, key);
            write_u32(out, static_cast<uint32_t>(proto.size()));
            out.write(reinterpret_cast<const char*>(proto.data()),
                      static_cast<std::streamsize>(proto.size() * sizeof(float)));
        }
    };

    write_u32(out, static_cast<uint32_t>(center_vector_.size()));
    if (!center_vector_.empty()) {
        out.write(reinterpret_cast<const char*>(center_vector_.data()),
                  static_cast<std::streamsize>(center_vector_.size() * sizeof(float)));
    }
    write_vec_map(prototypes_);
    write_vec_map(centered_prototypes_);
    write_vec_map(negative_prototypes_);
    out.flush();
    const bool ok = static_cast<bool>(out);
    out.close();
    if (!ok) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }

    std::filesystem::rename(temp_path, target_path, ec);
    if (ec) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }
    return true;
}

bool IntentClassifier::load_prototypes(const std::string& path) {
    if (!adapter_ || !adapter_->ready()) return false;
    if (defs_->calibration.mrl_dimension > 0 && adapter_->dimension() > 0 &&
        defs_->calibration.mrl_dimension > adapter_->dimension()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    uint32_t magic = 0, version = 0, count = 0;
    std::string fingerprint;
    uint64_t defs_hash = 0;
    uint32_t center_dim = 0;
    if (!read_u32(in, magic) || magic != kProtoMagic ||
        !read_u32(in, version) || version != kProtoVersion ||
        !read_str(in, fingerprint, kMaxKeyLen) ||
        fingerprint != adapter_->identity_fingerprint() ||
        !in.read(reinterpret_cast<char*>(&defs_hash), sizeof(defs_hash)) ||
        defs_hash != definitions_fingerprint(*defs_) ||
        !read_u32(in, center_dim) || center_dim > kMaxDim) {
        return false;
    }

    const int expected_dim = expected_dimension(*adapter_, defs_->calibration);
    if (center_dim > 0 && expected_dim > 0 && center_dim != static_cast<uint32_t>(expected_dim)) {
        return false;
    }
    std::vector<float> loaded_center(center_dim);
    if (center_dim > 0) {
        in.read(reinterpret_cast<char*>(loaded_center.data()),
                static_cast<std::streamsize>(center_dim * sizeof(float)));
        if (!in) return false;
        for (float v : loaded_center) {
            if (!std::isfinite(v)) return false;
        }
    }

    auto read_vec_map = [&](std::unordered_map<std::string, std::vector<float>>& dest) -> bool {
        if (!read_u32(in, count) || count > kMaxIntents) return false;
        for (uint32_t i = 0; i < count; ++i) {
            std::string key;
            uint32_t dim = 0;
            if (!read_str(in, key, kMaxKeyLen) || key.empty() ||
                !read_u32(in, dim) || dim == 0 || dim > kMaxDim ||
                (expected_dim > 0 && dim != static_cast<uint32_t>(expected_dim)) ||
                !defs_->find(key)) {
                return false;
            }
            std::vector<float> proto(dim);
            in.read(reinterpret_cast<char*>(proto.data()),
                    static_cast<std::streamsize>(dim * sizeof(float)));
            if (!in) return false;
            for (float v : proto) {
                if (!std::isfinite(v)) return false;
            }
            dest.emplace(std::move(key), std::move(proto));
        }
        return true;
    };

    std::unordered_map<std::string, std::vector<float>> loaded_raw, loaded_cen, loaded_neg;
    if (!read_vec_map(loaded_raw) || !read_vec_map(loaded_cen) || !read_vec_map(loaded_neg)) {
        return false;
    }
    if (in.peek() != std::char_traits<char>::eof()) return false;

    center_vector_       = std::move(loaded_center);
    prototypes_          = std::move(loaded_raw);
    centered_prototypes_ = std::move(loaded_cen);
    negative_prototypes_ = std::move(loaded_neg);
    return true;
}

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intent-recognizer/src/intent_recognizer.cpp
```cpp
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include "consilium/intentio/recognizer/text_preprocessor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace simulacrum::consilium::intentio {

namespace {

void truncate_top_k(std::vector<IntentMatch>& matches, int k) {
    if (k <= 0 || matches.size() <= static_cast<size_t>(k)) return;
    std::vector<IntentMatch> filtered;
    filtered.reserve(static_cast<size_t>(k));
    for (const auto& m : matches) {
        if (m.accepted && filtered.size() < static_cast<size_t>(k)) filtered.push_back(m);
    }
    for (const auto& m : matches) {
        if (!m.accepted && filtered.size() < static_cast<size_t>(k)) filtered.push_back(m);
    }
    std::sort(filtered.begin(), filtered.end(),
              [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    matches = std::move(filtered);
}

ClauseIntentResult evaluate_unit_clause(
        const IntentDefinitionSet& defs,
        const StateEnricher& enricher,
        const std::unordered_map<std::string, size_t>& def_idx,
        const ClauseInfo& clause,
        size_t clause_pos,
        size_t order,
        const std::map<std::string, std::string>& effective_cues,
        const std::vector<ClauseAttentionLink>& attentions,
        const SystemState& base_state,
        const IntentClassifier::ClassificationOutput& cls,
        bool has_text_matches,
        int top_k) {
    ClauseIntentResult cr;
    cr.clause_index = clause.index;
    cr.order        = order;
    cr.raw_text     = clause.raw_text;
    cr.clean_text   = clause.clean_text;
    cr.is_question  = clause.is_question;
    cr.cues         = effective_cues;
    cr.attentions   = attentions;

    SystemState unit_state = base_state;
    for (const auto& [ck, cv] : effective_cues) {
        if (!unit_state.has(ck)) unit_state.set(ck, cv);
    }

    const size_t n = defs.intents.size();
    ActivationMap act;
    for (const auto& def : defs.intents) act.emplace(def.key, IntentActivation{});

    if (has_text_matches) {
        for (const auto& def : defs.intents) {
            if (!def.has_text()) continue;
            auto sit = cls.per_clause_scores.find(def.key);
            if (sit == cls.per_clause_scores.end() || clause_pos >= sit->second.size()) continue;
            const float cal_s = sit->second[clause_pos];
            float raw_s = cal_s;
            auto rit = cls.per_clause_raw_scores.find(def.key);
            if (rit != cls.per_clause_raw_scores.end() && clause_pos < rit->second.size()) {
                raw_s = rit->second[clause_pos];
            }
            IntentMatch m;
            m.key            = def.key;
            m.raw_score      = raw_s;
            m.base_score     = cal_s;
            m.score          = cal_s;
            m.threshold      = def.threshold;
            m.accepted       = (cal_s >= def.threshold);
            m.source         = IntentSource::Text;
            m.role           = def.role;
            m.matched_clause = static_cast<int>(clause.index);
            m.metadata       = def.metadata;
            cr.matches.push_back(std::move(m));
        }
        std::sort(cr.matches.begin(), cr.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    std::unordered_map<std::string, size_t> match_idx;
    for (size_t i = 0; i < cr.matches.size(); ++i) match_idx[cr.matches[i].key] = i;

    std::vector<bool> stage0_state_fires(n, false);
    for (size_t i = 0; i < n; ++i) {
        const auto& def = defs.intents[i];
        if (!def.has_text() && def.has_trigger() && def.stage == 0) {
            const bool fires = evaluate_trigger(def.trigger, unit_state, act);
            stage0_state_fires[i] = fires;
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    bool has_modulators = false;
    for (const auto& def : defs.intents) {
        if (!def.modulators.empty()) { has_modulators = true; break; }
    }
    if (has_modulators && !cr.matches.empty()) {
        std::vector<float> cur_score(n, 0.0f);
        for (size_t i = 0; i < n; ++i) {
            const auto& def = defs.intents[i];
            auto mit = match_idx.find(def.key);
            if (mit != match_idx.end()) cur_score[i] = cr.matches[mit->second].base_score;
            else if (!def.has_text() && def.stage == 0 && stage0_state_fires[i]) cur_score[i] = 1.0f;
        }
        for (int pass = 0; pass < defs.modulation_passes; ++pass) {
            const std::vector<float> prev_score = cur_score;
            for (size_t i = 0; i < n; ++i) {
                const auto& def = defs.intents[i];
                auto mit = match_idx.find(def.key);
                if (mit == match_idx.end() || def.modulators.empty()) continue;
                float total_delta = 0.0f;
                std::vector<ScoreAdjustment> adjs;
                for (const auto& mod : def.modulators) {
                    if (mod.source == ModulatorSource::Intent) {
                        auto sit = def_idx.find(mod.key);
                        if (sit == def_idx.end()) continue;
                        const size_t s_idx = sit->second;
                        if (mod.same_clause && !defs.intents[s_idx].has_text()) continue;
                        const float src_s = prev_score[s_idx];
                        if (src_s < mod.min_score) continue;
                        if (mod.require_accepted && src_s < defs.intents[s_idx].threshold) continue;
                        const float contrib = mod.delta + mod.weight * src_s;
                        total_delta += contrib;
                        adjs.push_back({mod.key, "intent", contrib});
                    } else {
                        TriggerCondition tc{mod.key, mod.state_op, mod.state_value, ConditionSource::State, 0.0f};
                        if (evaluate_condition(tc, unit_state, act)) {
                            total_delta += mod.delta;
                            adjs.push_back({mod.key, "state", mod.delta});
                        }
                    }
                }
                cur_score[i] = std::max(-1.0f, std::min(1.0f, cr.matches[mit->second].base_score + total_delta));
                if (pass + 1 == defs.modulation_passes) {
                    auto& m = cr.matches[mit->second];
                    m.score       = cur_score[i];
                    m.accepted    = (m.score >= def.threshold);
                    m.adjustments = std::move(adjs);
                }
            }
        }
        std::sort(cr.matches.begin(), cr.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    for (auto& m : cr.matches) {
        const IntentDefinition* def = defs.find(m.key);
        m.stage = def ? def->stage : 0;
        if (def && !def->has_trigger()) act[m.key] = IntentActivation{m.accepted, m.score};
    }

    for (size_t idx : defs.evaluation_order) {
        const auto& def = defs.intents[idx];
        if (!def.has_trigger()) continue;
        const bool fires = (!def.has_text() && def.stage == 0)
                               ? stage0_state_fires[idx]
                               : evaluate_trigger(def.trigger, unit_state, act);
        if (def.has_text()) {
            IntentMatch* m = nullptr;
            for (auto& x : cr.matches)
                if (x.key == def.key) { m = &x; break; }
            if (m) {
                if (!fires)           m->accepted = false;
                else if (m->accepted) m->source   = IntentSource::Hybrid;
                act[def.key] = IntentActivation{m->accepted, m->score};
            } else {
                act[def.key] = IntentActivation{false, 0.0f};
            }
        } else {
            if (fires) {
                IntentMatch m;
                m.key = def.key; m.raw_score = 1.0f; m.base_score = 1.0f; m.score = 1.0f;
                m.threshold = def.threshold; m.accepted = true; m.source = IntentSource::State;
                m.role = def.role; m.metadata = def.metadata; m.stage = def.stage;
                cr.state_matches.push_back(std::move(m));
            }
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    std::sort(cr.state_matches.begin(), cr.state_matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) {
                  if (a.stage != b.stage) return a.stage > b.stage;
                  return a.key < b.key;
              });

    std::vector<IntentMatch> accepted;
    for (const auto& m : cr.matches)       if (m.accepted) accepted.push_back(m);
    for (const auto& m : cr.state_matches) accepted.push_back(m);
    if (!accepted.empty()) {
        cr.primary_intent = accepted.front().key;
        cr.confidence     = accepted.front().score;
    }
    cr.state = enricher.enrich(accepted, unit_state);
    truncate_top_k(cr.matches, top_k);
    return cr;
}

} // namespace

IntentRecognizer::IntentRecognizer(EmbeddingAdapter::Ptr adapter,
                                   std::shared_ptr<const IntentDefinitionSet> defs)
    : adapter_(std::move(adapter)), defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
    classifier_ = std::make_shared<IntentClassifier>(adapter_, defs_);
    enricher_   = std::make_shared<StateEnricher>(defs_);
    top_k_.store(defs_->default_top_k, std::memory_order_relaxed);
}

bool IntentRecognizer::build_prototypes(std::string* error_out) {
    return classifier_->build_prototypes(error_out);
}
bool IntentRecognizer::save_prototypes(const std::string& path) const {
    return classifier_->save_prototypes(path);
}
bool IntentRecognizer::load_prototypes(const std::string& path) {
    return classifier_->load_prototypes(path);
}

IntentResult IntentRecognizer::last_result() const {
    std::lock_guard<std::mutex> lock(last_mutex_);
    return last_;
}

IntentResult IntentRecognizer::process(const IntentQuery& query) {
    const auto t0 = std::chrono::steady_clock::now();
    IntentResult r;
    const bool is_enabled = enabled_.load(std::memory_order_acquire);
    r.enabled = is_enabled;
    r.state   = query.state;

    if (!is_enabled) {
        r.status = IntentStatus::Disabled;
        r.mode   = "disabled";
        std::lock_guard<std::mutex> lock(last_mutex_);
        last_ = r;
        return r;
    }

    // [0] Pre-filter Tahap 1: pemecahan klausa + ekstraksi cue (SPOK/role cues)
    SystemState working_state = query.state;
    if (query.has_text()) {
        TextPreprocessor prep(defs_->preprocessing);
        r.clauses = prep.process(query.text);
        for (const auto& cl : r.clauses) {
            for (const auto& [ck, cv] : cl.extracted_cues) {
                if (!working_state.has(ck)) working_state.set(ck, cv);
            }
        }
    }

    r.mode = query.has_text()
                 ? (query.has_state() ? "hybrid" : "text")
                 : (query.has_state() ? "state" : "none");

    const int k = query.top_k > 0 ? query.top_k : top_k_.load(std::memory_order_acquire);

    // Semua intent mulai dengan status "tidak aktif".
    ActivationMap act;
    for (const auto& def : defs_->intents) act.emplace(def.key, IntentActivation{});

    bool has_text_intents = false;
    for (const auto& def : defs_->intents) {
        if (def.has_text()) { has_text_intents = true; break; }
    }

    // [1] Klasifikasi teks (tahap 0) — skor seluruh kandidat sebelum gate & top-K
    IntentClassifier::ClassificationOutput cls;
    if (query.has_text() && has_text_intents) {
        if (!adapter_ || !adapter_->ready()) {
            r.status = IntentStatus::NotReady;
            r.error_message = "embedding adapter belum siap; jalur teks dilewati";
        } else if (!classifier_->has_prototypes()) {
            r.status = IntentStatus::NotReady;
            r.error_message = "prototype intent teks belum dibangun; jalur teks dilewati";
        } else {
            cls = classifier_->classify_clauses(r.clauses, 0);
            r.matches = std::move(cls.matches);
            if (r.matches.empty()) {
                r.status = IntentStatus::EmbeddingFailed;
                r.error_message = "embedding query gagal";
            }
        }
    }

    const size_t n = defs_->intents.size();
    std::unordered_map<std::string, size_t> def_idx;
    def_idx.reserve(n);
    for (size_t i = 0; i < n; ++i) def_idx[defs_->intents[i].key] = i;

    std::unordered_map<std::string, size_t> match_idx;
    for (size_t i = 0; i < r.matches.size(); ++i) match_idx[r.matches[i].key] = i;

    // [1.5] Evaluasi awal state-only stage 0 agar bisa memodulasi intent teks di [2]
    std::vector<bool> stage0_state_fires(n, false);
    for (size_t i = 0; i < n; ++i) {
        const auto& def = defs_->intents[i];
        if (!def.has_text() && def.has_trigger() && def.stage == 0) {
            const bool fires = evaluate_trigger(def.trigger, working_state, act);
            stage0_state_fires[i] = fires;
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    // [2] Modulasi sinkron (saling menguatkan & melemahkan antar-intent / state)
    bool has_modulators = false;
    for (const auto& def : defs_->intents) {
        if (!def.modulators.empty()) { has_modulators = true; break; }
    }
    if (has_modulators && !r.matches.empty()) {
        std::vector<float> cur_score(n, 0.0f);
        std::vector<int>   best_clause(n, -1);
        for (size_t i = 0; i < n; ++i) {
            const auto& def = defs_->intents[i];
            auto mit = match_idx.find(def.key);
            if (mit != match_idx.end()) {
                cur_score[i]   = r.matches[mit->second].base_score;
                best_clause[i] = r.matches[mit->second].matched_clause;
            } else if (!def.has_text() && def.stage == 0 && stage0_state_fires[i]) {
                cur_score[i] = 1.0f;
            }
        }

        for (int pass = 0; pass < defs_->modulation_passes; ++pass) {
            const std::vector<float> prev_score = cur_score;
            for (size_t i = 0; i < n; ++i) {
                const auto& def = defs_->intents[i];
                auto mit = match_idx.find(def.key);
                if (mit == match_idx.end() || def.modulators.empty()) continue;

                float total_delta = 0.0f;
                std::vector<ScoreAdjustment> adjs;
                for (const auto& mod : def.modulators) {
                    if (mod.source == ModulatorSource::Intent) {
                        auto sit = def_idx.find(mod.key);
                        if (sit == def_idx.end()) continue;
                        const size_t s_idx = sit->second;
                        float src_s = prev_score[s_idx];

                        if (mod.same_clause) {
                            const int tc = best_clause[i];
                            auto pit = cls.per_clause_scores.find(mod.key);
                            if (tc < 0 || pit == cls.per_clause_scores.end() ||
                                static_cast<size_t>(tc) >= pit->second.size()) {
                                continue;
                            }
                            src_s = pit->second[static_cast<size_t>(tc)];
                        }

                        if (src_s < mod.min_score) continue;
                        if (mod.require_accepted && src_s < defs_->intents[s_idx].threshold) continue;
                        const float contrib = mod.delta + mod.weight * src_s;
                        total_delta += contrib;
                        adjs.push_back({mod.key, "intent", contrib});
                    } else {
                        TriggerCondition tc{mod.key, mod.state_op, mod.state_value, ConditionSource::State, 0.0f};
                        if (evaluate_condition(tc, working_state, act)) {
                            total_delta += mod.delta;
                            adjs.push_back({mod.key, "state", mod.delta});
                        }
                    }
                }
                const float base = r.matches[mit->second].base_score;
                cur_score[i] = std::max(-1.0f, std::min(1.0f, base + total_delta));
                if (pass + 1 == defs_->modulation_passes) {
                    auto& m = r.matches[mit->second];
                    m.score       = cur_score[i];
                    m.accepted    = (m.score >= def.threshold);
                    m.adjustments = std::move(adjs);
                }
            }
        }
        std::sort(r.matches.begin(), r.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    // Intent teks tanpa trigger langsung final; hybrid menunggu trigger-nya.
    for (auto& m : r.matches) {
        const IntentDefinition* def = defs_->find(m.key);
        m.stage = def ? def->stage : 0;
        if (def && !def->has_trigger()) {
            act[m.key] = IntentActivation{m.accepted, m.score};
        }
    }

    // [3] Evaluasi trigger dalam urutan topologis (dependensi sudah final).
    for (size_t idx : defs_->evaluation_order) {
        const auto& def = defs_->intents[idx];
        if (!def.has_trigger()) continue;

        const bool fires = (!def.has_text() && def.stage == 0)
                               ? stage0_state_fires[idx]
                               : evaluate_trigger(def.trigger, working_state, act);

        if (def.has_text()) {
            IntentMatch* m = nullptr;
            for (auto& x : r.matches)
                if (x.key == def.key) { m = &x; break; }

            if (m) {
                if (!fires)          m->accepted = false;
                else if (m->accepted) m->source  = IntentSource::Hybrid;
                act[def.key] = IntentActivation{m->accepted, m->score};
            } else {
                // Tidak masuk top-K / prototype gagal → tidak aktif.
                act[def.key] = IntentActivation{false, 0.0f};
            }
        } else {
            if (fires) {
                IntentMatch m;
                m.key       = def.key;
                m.raw_score  = 1.0f;
                m.base_score = 1.0f;
                m.score     = 1.0f;
                m.threshold = def.threshold;
                m.accepted  = true;
                m.source    = IntentSource::State;
                m.role       = def.role;
                m.metadata  = def.metadata;
                m.stage     = def.stage;
                r.state_matches.push_back(std::move(m));
            }
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    // State matches: paling spesifik (stage terdalam) dulu.
    std::sort(r.state_matches.begin(), r.state_matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) {
                  if (a.stage != b.stage) return a.stage > b.stage;
                  return a.key < b.key;
              });

    // [3] Accepted: teks dulu (intent pengguna), lalu sinyal state.
    std::vector<IntentMatch> accepted;
    for (const auto& m : r.matches)
        if (m.accepted) accepted.push_back(m);
    for (const auto& m : r.state_matches)
        accepted.push_back(m);

    if (!accepted.empty()) {
        r.primary_intent = accepted.front().key;
        r.confidence     = accepted.front().score;
    }
    for (const auto& m : accepted)
        r.max_stage = std::max(r.max_stage, m.stage);

    // [4] Enrich (termasuk cue yang diekstrak). Enricher menerapkan stage terdalam lebih dulu.
    r.state = enricher_->enrich(accepted, working_state);

    // [4.5] Evaluasi berurutan per klausa (multi-question) dengan cue inheritance berbasis attention
    if (query.has_text() && !r.clauses.empty() && defs_->preprocessing.multi_question.evaluate_per_unit) {
        const size_t start_pos = (r.clauses.size() > 1 && r.clauses[0].is_full_text) ? 1 : 0;
        std::vector<std::map<std::string, std::string>> unit_cues(r.clauses.size());
        for (size_t c = start_pos; c < r.clauses.size(); ++c) {
            unit_cues[c] = r.clauses[c].extracted_cues;
        }
        if (defs_->clause_attention.enabled && defs_->clause_attention.inherit_cues &&
            cls.clause_attentions.size() == r.clauses.size()) {
            for (size_t c = start_pos; c < r.clauses.size(); ++c) {
                // Urutkan link berdasarkan bobot attention tertinggi; cue lokal tidak pernah ditimpa.
                auto links = cls.clause_attentions[c];
                std::sort(links.begin(), links.end(),
                          [](const ClauseAttentionLink& a, const ClauseAttentionLink& b) {
                              return a.weight > b.weight;
                          });
                for (const auto& link : links) {
                    if (link.weight < defs_->clause_attention.min_cue_attention) continue;
                    if (link.source_clause >= r.clauses.size()) continue;
                    for (const auto& [ck, cv] : r.clauses[link.source_clause].extracted_cues) {
                        if (unit_cues[c].find(ck) == unit_cues[c].end()) {
                            unit_cues[c].emplace(ck, cv);
                        }
                    }
                }
            }
        }

        const bool has_text_matches = !r.matches.empty();
        for (size_t c = start_pos; c < r.clauses.size(); ++c) {
            const auto& atts = (c < cls.clause_attentions.size())
                                   ? cls.clause_attentions[c]
                                   : std::vector<ClauseAttentionLink>{};
            r.clause_results.push_back(evaluate_unit_clause(
                *defs_, *enricher_, def_idx, r.clauses[c], c, c - start_pos,
                unit_cues[c], atts, query.state, cls, has_text_matches, k));
        }
    }

    // [5] Terapkan batas top-K SETELAH gate & dependensi dievaluasi,
    //     dengan memprioritaskan match yang accepted lalu urutan skor.
    truncate_top_k(r.matches, k);

    r.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    {
        std::lock_guard<std::mutex> lock(last_mutex_);
        last_ = r;
    }
    return r;
}

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intent-recognizer/src/state_enricher.cpp
```cpp
#include "consilium/intentio/recognizer/state_enricher.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace simulacrum::consilium::intentio {

StateEnricher::StateEnricher(std::shared_ptr<const IntentDefinitionSet> defs)
    : defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
}

std::string StateEnricher::expand(const std::string& tpl,
                                  const IntentMatch& m,
                                  const SystemState& base) {
    std::string out;
    out.reserve(tpl.size());
    size_t i = 0;
    while (i < tpl.size()) {
        if (tpl[i] == '{') {
            const size_t close = tpl.find('}', i + 1);
            if (close != std::string::npos) {
                const std::string token = tpl.substr(i + 1, close - i - 1);
                if (token == "key")   { out += m.key; i = close + 1; continue; }
                if (token == "score") {
                    std::ostringstream oss;
                    oss << std::fixed << std::setprecision(3) << m.score;
                    out += oss.str();
                    i = close + 1;
                    continue;
                }
                if (token.rfind("state.", 0) == 0) {
                    out += base.get_string(token.substr(6));
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(tpl[i]);
        ++i;
    }
    return out;
}

SystemState StateEnricher::enrich(const std::vector<IntentMatch>& accepted,
                                  const SystemState& base) const {
    SystemState out = base;

    if (default_enabled_) {
        // Diagnostik mengikuti urutan primary (teks dulu).
        if (defs_->emit_diagnostics) {
            if (!accepted.empty()) {
                out.set("intent.primary",    accepted.front().key);
                out.set("intent.confidence", accepted.front().score);
                out.set("intent.count",      static_cast<int>(accepted.size()));
                out.set("intent.source",     intent_source_name(accepted.front().source));
            }
            for (const auto& m : accepted) {
                out.set("intent.has." + m.key, true);
            }
        }

        // Prioritas nilai: base_state menang → stage lebih DALAM menang →
        // dalam stage sama, urutan accepted (skor tertinggi / teks dulu) menang.
        std::vector<const IntentMatch*> ordered;
        ordered.reserve(accepted.size());
        for (const auto& m : accepted) ordered.push_back(&m);
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const IntentMatch* a, const IntentMatch* b) {
                             return a->stage > b->stage;
                         });

        for (const IntentMatch* m : ordered) {
            const IntentDefinition* def = defs_->find(m->key);
            if (!def) continue;
            for (const auto& [k, tpl] : def->state_enrichment) {
                if (!out.has(k)) out.set(k, expand(tpl, *m, base));
            }
        }
    }

    if (custom_) custom_(accepted, base, out);
    return out;
}

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intent-recognizer/src/text_preprocessor.cpp
```cpp
#include "consilium/intentio/recognizer/text_preprocessor.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace simulacrum::consilium::intentio {

namespace {

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string trim_ws(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string collapse_ws(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool in_ws = true;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!in_ws) {
                out.push_back(' ');
                in_ws = true;
            }
        } else {
            out.push_back(c);
            in_ws = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool is_word_separator(unsigned char c) {
    if (c >= 0x80) return false; // UTF-8 multibyte character -> part of word
    return !std::isalnum(c) && c != '_';
}

bool has_word_boundaries(const std::string& text, size_t pos, size_t len) {
    const bool left_ok  = (pos == 0) || is_word_separator(static_cast<unsigned char>(text[pos - 1]));
    const bool right_ok = (pos + len >= text.size()) ||
                          is_word_separator(static_cast<unsigned char>(text[pos + len]));
    return left_ok && right_ok;
}

bool is_clause_punctuation(const std::string& text, size_t pos, const std::string& delim) {
    if (delim.empty() || pos + delim.size() > text.size()) return false;
    if (text.compare(pos, delim.size(), delim) != 0) return false;
    // Titik dan koma hanya memisah klausa bila diikuti spasi/akhir string
    // agar nama file/angka (main.cpp, v1.2, 1,000) tidak terpotong.
    if (delim == "." || delim == ",") {
        const size_t after = pos + delim.size();
        return after >= text.size() || std::isspace(static_cast<unsigned char>(text[after]));
    }
    return true;
}

struct SplitSegment {
    std::string text;
    bool        ended_with_qmark = false;
};

std::vector<SplitSegment> split_by_delimiters(const std::string& text,
                                              const std::vector<std::string>& delims) {
    std::vector<std::string> sorted = delims;
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        bool is_qmark = false;
        for (const auto& d : sorted) {
            if (!d.empty() && is_clause_punctuation(text, i, d)) {
                matched_len = d.size();
                is_qmark = (d == "?");
                break;
            }
        }
        if (matched_len > 0) {
            std::string seg = trim_ws(text.substr(start, i - start));
            if (!seg.empty()) out.push_back({std::move(seg), is_qmark});
            i += matched_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), false});
    return out;
}

std::vector<SplitSegment> split_by_connectors(const SplitSegment& seg,
                                              const std::vector<std::string>& connectors) {
    if (connectors.empty()) return {seg};

    const std::string& text = seg.text;
    std::vector<std::string> sorted;
    sorted.reserve(connectors.size());
    for (const auto& c : connectors) {
        std::string lc = ascii_lower(trim_ws(c));
        if (!lc.empty()) sorted.push_back(std::move(lc));
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

    const std::string lower = ascii_lower(text);
    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        for (const auto& conn : sorted) {
            if (i + conn.size() <= lower.size() &&
                lower.compare(i, conn.size(), conn) == 0 &&
                has_word_boundaries(lower, i, conn.size())) {
                matched_len = conn.size();
                break;
            }
        }
        if (matched_len > 0) {
            std::string piece = trim_ws(text.substr(start, i - start));
            if (!piece.empty()) out.push_back({std::move(piece), false});
            i += matched_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), seg.ended_with_qmark});
    else if (!out.empty()) out.back().ended_with_qmark = seg.ended_with_qmark;
    return out;
}

std::vector<std::string> normalize_lower_sorted(const std::vector<std::string>& list) {
    std::vector<std::string> sorted;
    sorted.reserve(list.size());
    for (const auto& s : list) {
        std::string ls = ascii_lower(trim_ws(s));
        if (!ls.empty()) sorted.push_back(std::move(ls));
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    return sorted;
}

bool starts_with_word(const std::string& lower_text, const std::vector<std::string>& sorted_words) {
    for (const auto& w : sorted_words) {
        if (lower_text.size() >= w.size() &&
            lower_text.compare(0, w.size(), w) == 0 &&
            has_word_boundaries(lower_text, 0, w.size())) {
            return true;
        }
    }
    return false;
}

bool contains_word(const std::string& lower_text, const std::vector<std::string>& sorted_words) {
    for (const auto& w : sorted_words) {
        size_t pos = 0;
        while ((pos = lower_text.find(w, pos)) != std::string::npos) {
            if (has_word_boundaries(lower_text, pos, w.size())) return true;
            ++pos;
        }
    }
    return false;
}

std::vector<SplitSegment> split_question_conjunctions(const SplitSegment& seg,
                                                      const MultiQuestionConfig& mq) {
    if (!mq.enabled || mq.split_conjunctions.empty() || mq.question_markers.empty()) {
        return {seg};
    }
    const auto conjs   = normalize_lower_sorted(mq.split_conjunctions);
    const auto markers = normalize_lower_sorted(mq.question_markers);
    const std::string& text = seg.text;
    const std::string lower = ascii_lower(text);

    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        for (const auto& c : conjs) {
            if (i + c.size() <= lower.size() &&
                lower.compare(i, c.size(), c) == 0 &&
                has_word_boundaries(lower, i, c.size())) {
                matched_len = c.size();
                break;
            }
        }
        if (matched_len > 0) {
            const std::string lhs_raw   = trim_ws(text.substr(start, i - start));
            const std::string rhs_lower = trim_ws(lower.substr(i + matched_len));
            const std::string lhs_lower = ascii_lower(lhs_raw);
            const bool split_here = !lhs_raw.empty() && !rhs_lower.empty() &&
                (starts_with_word(rhs_lower, markers) ||
                 (contains_word(lhs_lower, markers) && contains_word(rhs_lower, markers)));
            if (split_here) {
                out.push_back({lhs_raw, false});
                i += matched_len;
                start = i;
                continue;
            }
        }
        ++i;
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), seg.ended_with_qmark});
    else if (!out.empty()) out.back().ended_with_qmark = seg.ended_with_qmark;
    return out;
}

std::string strip_leading_word(const std::string& text,
                               const std::vector<std::string>& sorted_leading,
                               size_t min_chars) {
    if (sorted_leading.empty()) return text;
    std::string cur = trim_ws(text);
    bool stripped = true;
    while (stripped) {
        stripped = false;
        const std::string lower = ascii_lower(cur);
        for (const auto& w : sorted_leading) {
            if (lower.size() > w.size() &&
                lower.compare(0, w.size(), w) == 0 &&
                has_word_boundaries(lower, 0, w.size())) {
                std::string rest = trim_ws(cur.substr(w.size()));
                if (rest.size() >= min_chars) {
                    cur = std::move(rest);
                    stripped = true;
                }
                break;
            }
        }
    }
    return cur;
}

void apply_cues(ClauseInfo& clause, const std::vector<CueRule>& cues) {
    clause.clean_text = clause.raw_text;
    if (cues.empty()) return;

    std::string working = clause.raw_text;
    for (const auto& rule : cues) {
        std::vector<std::string> pats;
        pats.reserve(rule.patterns.size());
        for (const auto& p : rule.patterns) {
            std::string lp = ascii_lower(trim_ws(p));
            if (!lp.empty()) pats.push_back(std::move(lp));
        }
        std::sort(pats.begin(), pats.end(),
                  [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

        std::string lower = ascii_lower(working);
        bool matched = false;
        for (const auto& pat : pats) {
            size_t pos = 0;
            while ((pos = lower.find(pat, pos)) != std::string::npos) {
                if (!has_word_boundaries(lower, pos, pat.size())) {
                    pos += 1;
                    continue;
                }
                matched = true;
                if (rule.strip_from_clause) {
                    working.replace(pos, pat.size(), " ");
                    lower.replace(pos, pat.size(), " ");
                } else {
                    pos += pat.size();
                }
            }
        }
        if (matched && !rule.key.empty()) {
            clause.extracted_cues[rule.key] = rule.value;
        }
    }
    std::string cleaned = collapse_ws(working);
    if (!cleaned.empty()) clause.clean_text = std::move(cleaned);
}

} // namespace

TextPreprocessor::TextPreprocessor(const PreprocessingConfig& cfg) : cfg_(cfg) {}

std::vector<ClauseInfo> TextPreprocessor::process(const std::string& text) const {
    const std::string trimmed = trim_ws(text);
    if (trimmed.empty()) return {};

    const auto qmarkers = normalize_lower_sorted(cfg_.multi_question.question_markers);
    const auto leading  = normalize_lower_sorted(cfg_.multi_question.strip_leading_conjunctions);

    std::vector<SplitSegment> parts;
    if (cfg_.clause_split.enabled || cfg_.multi_question.enabled) {
        const auto& delims = cfg_.clause_split.delimiters;
        auto first_pass = delims.empty()
            ? std::vector<SplitSegment>{{trimmed, false}}
            : split_by_delimiters(trimmed, delims);
        for (const auto& seg : first_pass) {
            auto sub = split_by_connectors(seg, cfg_.clause_split.connectors);
            for (const auto& s : sub) {
                auto qsub = split_question_conjunctions(s, cfg_.multi_question);
                for (auto& qp : qsub) {
                    if (parts.size() >= 1 && cfg_.multi_question.enabled) {
                        qp.text = strip_leading_word(qp.text, leading, cfg_.clause_split.min_clause_chars);
                    }
                    if (qp.text.size() >= cfg_.clause_split.min_clause_chars) {
                        parts.push_back(std::move(qp));
                    }
                }
            }
        }
        if (cfg_.clause_split.max_clauses > 0 && parts.size() > cfg_.clause_split.max_clauses) {
            const size_t keep = cfg_.clause_split.max_clauses;
            for (size_t i = keep; i < parts.size(); ++i) {
                parts[keep - 1].text += " " + parts[i].text;
                parts[keep - 1].ended_with_qmark = parts[keep - 1].ended_with_qmark || parts[i].ended_with_qmark;
            }
            parts.resize(keep);
        }
    }

    auto detect_question = [&](const SplitSegment& s) -> bool {
        if (s.ended_with_qmark || s.text.find('?') != std::string::npos) return true;
        return !qmarkers.empty() && contains_word(ascii_lower(s.text), qmarkers);
    };

    std::vector<ClauseInfo> out;
    if (parts.size() <= 1) {
        const SplitSegment single = parts.empty() ? SplitSegment{trimmed, trimmed.find('?') != std::string::npos} : parts[0];
        ClauseInfo full;
        full.index        = 0;
        full.raw_text     = single.text;
        full.is_full_text = true;
        full.is_question  = detect_question(single);
        apply_cues(full, cfg_.cues);
        out.push_back(std::move(full));
        return out;
    }

    if (cfg_.clause_split.include_full_text) {
        ClauseInfo full;
        full.index        = 0;
        full.raw_text     = trimmed;
        full.is_full_text = true;
        full.is_question  = detect_question({trimmed, trimmed.find('?') != std::string::npos});
        apply_cues(full, cfg_.cues);
        out.push_back(std::move(full));
    }
    for (auto& p : parts) {
        ClauseInfo c;
        c.index        = out.size();
        c.is_question  = detect_question(p);
        c.raw_text     = std::move(p.text);
        c.is_full_text = false;
        apply_cues(c, cfg_.cues);
        out.push_back(std::move(c));
    }
    return out;
}

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intent-recognizer/tests/test_multi_filter.cpp
```cpp
// Unit test untuk Multi-Filter Tahap 1 (SPOK/Klausa Bahasa Berspasi),
// Kalibrasi Centering, Negative Examples, dan Modulasi Saling Menguatkan/Melemahkan.
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include "consilium/intentio/recognizer/text_preprocessor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::consilium::intentio;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

// MockAdapter dengan anisotropy cone (komponen dimensi 0 selalu tinggi = 1.5)
// untuk meniru similarity floor tinggi (~0.6-0.8) pada model embedding nyata.
class AnisotropicMockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 7; }
    std::string identity_fingerprint() const override { return "aniso-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_) return {};
        std::string t = text;
        for (char& c : t) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        }
        // Dimensi 0: shared cone bias agar cosine mentah kalimat acak > 0.65
        std::vector<float> v = {1.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const std::vector<std::vector<std::string>> kw = {
            {"halo", "hello", "hi"},                          // dim 1: greet
            {"debug", "fix", "perbaiki"},                     // dim 2: action debug
            {"kode", "code", "bug", "error", "main.cpp"},     // dim 3: domain code
            {"tampilkan", "show", "cari", "pesan", "catatan"},// dim 4: domain rag
            {"kabar", "cuaca", "santai"}                      // dim 5: chitchat/bg
        };
        bool any = false;
        for (size_t d = 0; d < kw.size(); ++d) {
            for (const auto& k : kw[d]) {
                if (t.find(k) != std::string::npos) {
                    v[d + 1] += 0.9f;
                    any = true;
                }
            }
        }
        if (!any) v[6] = 0.6f; // noise arah acak
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kV4Json = R"JSON({
  "version": 4,
  "defaults": { "threshold": 0.35, "top_k": 5, "modulation_passes": 1 },
  "preprocessing": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "kemudian", "then", "and then"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "aku", "i", "my"], "strip_from_clause": false },
      { "key": "cue.actor", "value": "assistant", "patterns": ["kamu", "you", "your"], "strip_from_clause": false },
      { "key": "cue.time", "value": "past", "patterns": ["kemarin", "tadi", "yesterday"], "strip_from_clause": true }
    ]
  },
  "calibration": {
    "centering": true,
    "background_examples": ["cuaca cerah hari ini", "apa kabar santai"]
  },
  "intents": [
    {
      "key": "action.greet",
      "role": "action",
      "examples": ["halo", "hello", "hi"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "domain.rag", "min_score": 0.4, "delta": -0.15, "same_clause": true }
      ]
    },
    {
      "key": "action.debug",
      "role": "action",
      "examples": ["debug", "fix this", "perbaiki"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "domain.code", "min_score": 0.3, "delta": 0.20, "same_clause": true }
      ]
    },
    {
      "key": "domain.code",
      "role": "domain",
      "examples": ["kode bug error main.cpp", "code error"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "action.debug", "min_score": 0.3, "delta": 0.25, "same_clause": true },
        { "source": "state", "key": "mode", "op": "eq", "value": "coding", "delta": 0.10 }
      ],
      "state_enrichment": { "code.active": "true" }
    },
    {
      "key": "domain.rag",
      "role": "domain",
      "examples": ["tampilkan pesan saya", "show my notes", "cari catatan"],
      "negative_examples": ["apa kabar santai"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "action.greet", "min_score": 0.4, "delta": -0.40, "same_clause": true }
      ],
      "state_enrichment": { "rag.active": "true" }
    },
    {
      "key": "rag.filter.user",
      "trigger": { "conditions": [
        { "source": "intent", "key": "domain.rag", "op": "active" },
        { "key": "cue.actor", "op": "eq", "value": "user" }
      ] },
      "state_enrichment": { "rag.role_filter": "user" }
    },
    {
      "key": "chat.fallback",
      "trigger": { "conditions": [
        { "source": "intent", "key": "action.greet", "op": "not_active" },
        { "source": "intent", "key": "domain.code", "op": "not_active" },
        { "source": "intent", "key": "domain.rag", "op": "not_active" }
      ] },
      "state_enrichment": { "procedure": "general_chat" }
    }
  ]
})JSON";

void test_preprocessor_clauses_and_cues() {
    auto defs = parse_definitions(kV4Json);
    TextPreprocessor prep(defs.preprocessing);

    // main.cpp tidak terpotong di '.', 'i' tidak cocok di dalam 'ini' atau 'perbaiki',
    // 'kemarin' ter-strip dari clean_text klausa terkait.
    auto clauses = prep.process("Halo, please fix main.cpp lalu tampilkan pesan saya kemarin");
    require(clauses.size() == 4, "harus terpecah menjadi full_text + 3 klausa");
    require(clauses[1].raw_text == "Halo", "klausa 1");
    require(clauses[2].raw_text == "please fix main.cpp", "main.cpp tidak terpecah");
    require(clauses[2].extracted_cues.count("cue.actor") == 0, "kata 'fix'/'main' tidak memicu cue 'i'");
    require(clauses[3].clean_text == "tampilkan pesan saya", "cue 'kemarin' ter-strip");
    require(clauses[3].extracted_cues.at("cue.actor") == "user", "cue actor user");
    require(clauses[3].extracted_cues.at("cue.time") == "past", "cue time past");
}

void test_centering_rejects_noise_and_fires_fallback() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV4Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes v4");

    IntentQuery q;
    q.text = "zzz tidak dikenal sama sekali";
    auto res = r.process(q);
    require(res.ok(), "status ok");
    for (const auto& m : res.matches) {
        require(!m.accepted, "centering harus menolak teks tak dikenal: " + m.key);
    }
    require(res.primary_intent == "chat.fallback", "chat.fallback harus menyala untuk teks tak dikenal");
}

void test_multi_domain_and_same_clause_modulation() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV4Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes");

    // Kalimat majemuk multibahasa: greeting di klausa 1, code di klausa 2, rag di klausa 3
    IntentQuery q;
    q.text = "Halo, please fix main.cpp lalu tampilkan pesan saya kemarin";
    q.state.set("mode", "coding");
    auto res = r.process(q);

    require(res.state.get_bool("intent.has.action.greet"), "greet aktif dari klausa 1");
    require(res.state.get_bool("intent.has.domain.code"), "domain.code aktif dari klausa 2");
    require(res.state.get_bool("intent.has.domain.rag"), "domain.rag aktif dari klausa 3 (tidak tertekan greet klausa 1)");
    require(res.state.get_string("rag.role_filter") == "user", "cue.actor=user mengaktifkan rag.filter.user");
    require(!res.state.get_bool("intent.has.chat.fallback"), "fallback tidak aktif");

    // Pastikan saling menguatkan tercatat di adjustments domain.code
    bool found_code = false;
    for (const auto& m : res.matches) {
        if (m.key == "domain.code") {
            found_code = true;
            require(m.score > m.base_score, "domain.code harus mendapat boost dari action.debug & mode=coding");
            require(!m.adjustments.empty(), "adjustments harus terekam");
        }
    }
    require(found_code, "domain.code ada di matches");
}

void test_persistence_v4_with_centering() {
    const auto tmp = std::filesystem::temp_directory_path() /
        ("intent-v4-proto-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV4Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");

    IntentRecognizer r1(adapter, defs);
    require(r1.build_prototypes(), "build");
    require(r1.save_prototypes(tmp.string()), "save v3 proto.bin");

    IntentRecognizer r2(adapter, defs);
    require(r2.load_prototypes(tmp.string()), "load v3 proto.bin");
    IntentQuery q;
    q.text = "zzz tidak dikenal";
    auto res = r2.process(q);
    require(res.primary_intent == "chat.fallback", "hasil konsisten setelah load center & negative prototypes");

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

const char* kV5Json = R"JSON({
  "version": 5,
  "phase_0_preprocess": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "then"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "my"], "strip_from_clause": false },
      { "key": "cue.time", "value": "past", "patterns": ["kemarin", "yesterday"], "strip_from_clause": true }
    ]
  },
  "phase_1_classify": {
    "defaults": { "threshold": 0.35, "top_k": 5 },
    "calibration": {
      "centering": true,
      "background_examples": ["cuaca cerah hari ini", "apa kabar santai"]
    },
    "intents": [
      { "key": "action.greet", "role": "action", "examples": ["halo", "hello"] },
      { "key": "action.debug", "role": "action", "examples": ["debug", "fix"] },
      { "key": "domain.code",  "role": "domain", "examples": ["kode bug error main.cpp"] },
      { "key": "domain.rag",   "role": "domain", "examples": ["tampilkan pesan saya", "cari catatan"], "negative_examples": ["apa kabar santai"] }
    ]
  },
  "phase_2_modulate": {
    "passes": 1,
    "rules": [
      { "from": { "source": "intent", "key": "action.debug", "min_score": 0.3 }, "to": "domain.code", "delta": 0.25, "same_clause": true },
      { "from": { "source": "intent", "key": "domain.code",  "min_score": 0.3 }, "to": "action.debug", "delta": 0.20, "same_clause": true },
      { "from": { "source": "intent", "key": "action.greet", "min_score": 0.4 }, "to": ["domain.rag", "domain.code"], "delta": -0.40, "same_clause": true },
      { "from": { "source": "state",  "key": "mode", "op": "eq", "value": "coding" }, "to": "domain.code", "delta": 0.10 }
    ]
  },
  "phase_3_triggers": {
    "gates": [
      {
        "target": "domain.code",
        "match": "all",
        "conditions": [ { "source": "state", "key": "allow_code", "op": "ne", "value": "false" } ]
      }
    ],
    "derived": [
      {
        "key": "rag.filter.user",
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "user" }
        ]
      },
      {
        "key": "chat.fallback",
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "action.greet", "op": "not_active" },
          { "source": "intent", "key": "domain.code",  "op": "not_active" },
          { "source": "intent", "key": "domain.rag",   "op": "not_active" }
        ]
      }
    ]
  },
  "phase_4_enrich": {
    "emit_diagnostics": true,
    "by_intent": {
      "domain.code":     { "code.active": "true" },
      "rag.filter.user": { "rag.role_filter": "user" },
      "chat.fallback":   { "procedure": "general_chat" }
    }
  }
})JSON";

void test_v5_per_phase_config_and_validation() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV5Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes v5");

    // 1. Multi-clause + gate terbuka
    IntentQuery q;
    q.text = "Halo, fix main.cpp lalu tampilkan pesan saya kemarin";
    q.state.set("mode", "coding");
    auto res = r.process(q);
    require(res.state.get_bool("intent.has.action.greet"), "v5 greet");
    require(res.state.get_bool("code.active"), "v5 domain.code + gate");
    require(res.state.get_string("rag.role_filter") == "user", "v5 derived rag.filter.user");

    // 2. Gate phase_3 menutup domain.code
    IntentQuery q_gated = q;
    q_gated.state.set("allow_code", "false");
    auto res_g = r.process(q_gated);
    require(!res_g.state.get_bool("intent.has.domain.code"), "v5 gate menutup domain.code");

    // 3. Fallback pada teks tak dikenal
    IntentQuery q_unk;
    q_unk.text = "zzz tidak dikenal";
    auto res_u = r.process(q_unk);
    require(res_u.primary_intent == "chat.fallback", "v5 fallback");
    require(res_u.state.get_string("procedure") == "general_chat", "v5 enrich fallback");

    // 4. State-only v5 + emit_diagnostics: false
    auto defs_so = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 5,
      "phase_3_triggers": {
        "derived": [ { "key": "high_ctx", "conditions": [ { "key": "usage", "op": "gt", "value": 80 } ] } ]
      },
      "phase_4_enrich": {
        "emit_diagnostics": false,
        "by_intent": { "high_ctx": { "hint.brevity": "true" } }
      }
    })JSON"));
    IntentRecognizer r_so(nullptr, defs_so);
    IntentQuery q_so; q_so.state.set("usage", 90);
    auto res_so = r_so.process(q_so);
    require(res_so.primary_intent == "high_ctx", "state-only v5");
    require(res_so.state.get_bool("hint.brevity"), "enrich tanpa diagnostics");
    require(!res_so.state.has("intent.primary"), "emit_diagnostics=false menyembunyikan intent.primary");

    // 5. Validasi ketat batas per-phase
    auto throws = [](const char* j) {
        try { parse_definitions(j); return false; }
        catch (const std::exception&) { return true; }
    };
    require(throws(R"({"version":5,"intents":[]})"), "v5 tolak root datar");
    require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"],"trigger":{"conditions":[{"key":"k","op":"exists"}]}}]}})"),
            "v5 tolak trigger di phase_1");
    require(throws(R"({"version":5,"phase_3_triggers":{"gates":[{"target":"hantu","conditions":[{"key":"k","op":"exists"}]}]}})"),
            "v5 tolak gate target tak dikenal");
    require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_2_modulate":{"rules":[{"from":{"source":"intent","key":"a"},"to":"a","delta":0.1}]}})"),
            "v5 tolak self-modulation");
    require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_4_enrich":{"by_intent":{"hantu":{"x":"1"}}}})"),
            "v5 tolak by_intent tak dikenal");
}

// MockAdapter terkalibrasi tanpa anisotropy untuk menguji attention & multi-question secara deterministik.
class AttentionMockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 4; }
    std::string identity_fingerprint() const override { return "attn-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        }
        // dim 0: rag, dim 1: rag-followup, dim 2: code, dim 3: other
        std::vector<float> v(4, 0.0f);
        if (t.find("pesan") != std::string::npos || t.find("jawaban") != std::string::npos ||
            t.find("catatan") != std::string::npos || t.find("katakan") != std::string::npos) {
            v[0] += 1.0f;
        }
        if (t.find("intinya") != std::string::npos) {
            v[0] += 0.35f;
            v[1] += 0.85f;
        }
        if (t.find("fix") != std::string::npos || t.find("bug") != std::string::npos ||
            t.find("main.cpp") != std::string::npos) {
            v[2] += 1.0f;
        }
        if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f) v[3] = 1.0f;
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kMultiQuestionV5Json = R"JSON({
  "version": 5,
  "phase_0_preprocess": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "kemudian", "then"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "multi_question": {
      "enabled": true,
      "question_markers": ["apa", "apakah", "bagaimana", "kenapa", "siapa", "what", "how", "why"],
      "split_conjunctions": ["dan", "atau", "and"],
      "strip_leading_conjunctions": ["dan", "atau", "lalu", "and", "then"],
      "evaluate_per_unit": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "aku", "my"], "strip_from_clause": false },
      { "key": "cue.actor", "value": "assistant", "patterns": ["kamu", "anda", "your"], "strip_from_clause": false },
      { "key": "cue.time",  "value": "past", "patterns": ["kemarin", "tadi", "yesterday"], "strip_from_clause": true }
    ]
  },
  "phase_1_classify": {
    "defaults": { "threshold": 0.45, "top_k": 5 },
    "calibration": { "centering": false },
    "clause_attention": {
      "enabled": true,
      "temperature": 0.25,
      "self_weight": 0.65,
      "min_similarity": 0.30,
      "inherit_cues": true,
      "min_cue_attention": 0.40
    },
    "intents": [
      { "key": "domain.rag",  "role": "domain", "examples": ["apa pesan saya", "apa jawaban kamu"] },
      { "key": "domain.code", "role": "domain", "examples": ["fix bug di main.cpp"] }
    ]
  },
  "phase_3_triggers": {
    "derived": [
      {
        "key": "rag.filter.user",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "user" }
        ]
      },
      {
        "key": "rag.filter.assistant",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "assistant" }
        ]
      }
    ]
  },
  "phase_4_enrich": {
    "by_intent": {
      "domain.code":          { "code.active": "true" },
      "rag.filter.user":      { "rag.role_filter": "user" },
      "rag.filter.assistant": { "rag.role_filter": "assistant" }
    }
  }
})JSON";

void test_multi_question_ordered_and_clause_attention() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kMultiQuestionV5Json));
    auto adapter = std::make_shared<AttentionMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes multi-question");

    // 1. Konjungsi "dan" antar-pertanyaan dipecah, "bug dan error" TIDAK dipecah
    {
        IntentQuery q;
        q.text = "Apa yang saya katakan kemarin dan apa jawaban kamu? Lalu fix bug dan error di main.cpp";
        auto res = r.process(q);
        require(res.clause_results.size() == 3, "harus menghasilkan 3 unit klausa berurutan");

        // Urutan 0: pertanyaan user
        require(res.clause_results[0].order == 0 && res.clause_results[0].is_question, "Q1 is_question");
        require(res.clause_results[0].state.get_string("rag.role_filter") == "user", "Q1 filter user");
        require(res.clause_results[0].state.get_string("cue.time") == "past", "Q1 time past");

        // Urutan 1: pertanyaan assistant (cue lokal assistant TIDAK tertimpa user dari Q1!)
        require(res.clause_results[1].order == 1 && res.clause_results[1].is_question, "Q2 is_question");
        require(res.clause_results[1].state.get_string("rag.role_filter") == "assistant", "Q2 filter assistant terisolasi");
        require(res.clause_results[1].state.get_string("cue.time") == "past", "Q2 mewarisi cue.time=past lewat attention");

        // Urutan 2: perintah code ("bug dan error" tidak dipecah; tidak tercemar cue.actor/rag)
        require(res.clause_results[2].order == 2 && !res.clause_results[2].is_question, "U3 bukan pertanyaan");
        require(res.clause_results[2].primary_intent == "domain.code", "U3 domain.code");
        require(res.clause_results[2].state.get_bool("code.active"), "U3 code.active");
        require(!res.clause_results[2].state.has("rag.role_filter"), "U3 tidak tercemar rag.role_filter");
    }

    // 2. Elipsis + Attention: "Ini soal catatan saya kemarin. Apa intinya? Lalu fix main.cpp"
    {
        IntentQuery q;
        q.text = "Ini soal catatan saya kemarin. Apa intinya? Lalu fix main.cpp";
        auto res = r.process(q);
        require(res.clause_results.size() == 3, "3 klausa berurutan");
        // Klausa 1 ("Apa intinya") sendirian skornya di bawah 0.45 (~0.38), namun
        // sparse attention dari Klausa 0 mengangkat skor domain.rag >= 0.45 dan mewariskan cue.actor=user!
        require(res.clause_results[1].primary_intent == "domain.rag", "Q2 terangkat oleh attention Klausa 0");
        require(res.clause_results[1].state.get_string("rag.role_filter") == "user",
                "Q2 mewarisi cue.actor=user dari Klausa 0 via attention");
        require(!res.clause_results[1].attentions.empty(), "attention link tercatat");
        // Klausa 2 ("fix main.cpp") tetap terisolasi oleh sparse gate
        require(res.clause_results[2].primary_intent == "domain.code", "U3 tetap domain.code");
        require(!res.clause_results[2].state.has("rag.role_filter"), "U3 tidak mewarisi cue dari topik berbeda");
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"preprocessor clauses & cues (multibahasa berspasi)", test_preprocessor_clauses_and_cues},
        {"centering menolak noise & menyalakan fallback", test_centering_rejects_noise_and_fires_fallback},
        {"multi-domain + same_clause & saling menguatkan", test_multi_domain_and_same_clause_modulation},
        {"persistensi v4 center & negative prototypes", test_persistence_v4_with_centering},
        {"v5 konfigurasi per-phase & validasi ketat", test_v5_per_phase_config_and_validation},
        {"multi-question berurutan & clause attention", test_multi_question_ordered_and_clause_attention},
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR MULTI-FILTER TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
```

## File: submodules/intentio/primitives/intent-recognizer/tests/test_recognizer.cpp
```cpp
// Unit test intent-recognizer dengan MockAdapter (deterministik, tanpa model).
#include "consilium/intentio/recognizer/intent_recognizer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::consilium::intentio;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

// =============================================================================
// MOCK ADAPTER — 6 dimensi berbasis keyword, deterministik
// =============================================================================
class MockAdapter : public EmbeddingAdapter {
public:
    std::string fp = "mock-v1";
    bool fail_embed = false;

    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 6; }
    std::string identity_fingerprint() const override { return fp; }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_ || fail_embed) return {};
        std::string t = text;
        std::transform(t.begin(), t.end(), t.begin(), ::tolower);
        static const std::vector<std::vector<std::string>> kw = {
            {"halo", "hai", "hello"},                      // 0: greeting
            {"apa", "bagaimana", "kenapa"},                // 1: question
            {"debug", "bug", "error", "kode"},             // 2: code
            {"saya katakan", "pesan saya", "saya bilang"},  // 3: rag user
            {"jawabanmu", "responsmu", "kamu jawab"},      // 4: rag assistant
            {"terima kasih", "thanks"}                     // 5: thanks
        };
        std::vector<float> v(6, 0.05f);
        for (size_t d = 0; d < kw.size(); ++d)
            for (const auto& k : kw[d])
                if (t.find(k) != std::string::npos) v[d] += 1.0f;
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kDefsJson = R"JSON({
  "version": 2,
  "defaults": { "threshold": 0.5, "top_k": 3 },
  "intents": [
    { "key": "greeting", "examples": ["halo", "hai", "hello"],
      "state_enrichment": { "hint.greet": "true" } },
    { "key": "question", "examples": ["apa itu", "bagaimana cara", "kenapa begitu"] },
    { "key": "code.debug", "examples": ["debug kode ini", "perbaiki bug", "error kode"],
      "trigger": { "conditions": [ { "key": "mode", "op": "eq", "value": "code" } ] },
      "state_enrichment": { "procedure": "debug_protocol" } },
    { "key": "context_pressure",
      "trigger": { "conditions": [ { "key": "context_usage_percent", "op": "gt", "value": 80 } ] },
      "state_enrichment": { "hint.brevity": "true" } }
  ]
})JSON";

std::shared_ptr<IntentDefinitionSet> make_defs() {
    return std::make_shared<IntentDefinitionSet>(parse_definitions(kDefsJson));
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() /
               ("intent-recognizer-test-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};

// =============================================================================
// TESTS
// =============================================================================
void test_system_state() {
    SystemState s;
    s.set("a", 42); s.set("b", 3.5f); s.set("c", true); s.set("d", "teks");
    require(s.get_int("a") == 42, "get_int");
    require(std::abs(s.get_float("b") - 3.5f) < 1e-4, "get_float");
    require(s.get_bool("c"), "get_bool");
    require(s.get_string("d") == "teks", "get_string");
    require(s.get_int("missing", 7) == 7, "default value");
    require(!s.has("missing"), "has");
}

void test_definitions_parse_and_validate() {
    auto set = parse_definitions(kDefsJson);
    require(set.intents.size() == 4, "jumlah intent");
    require(set.default_top_k == 3, "default top_k");
    require(set.find("greeting")->threshold == 0.5f, "threshold inherit default");
    require(set.find("context_pressure")->threshold == 0.0f, "state-only threshold default 0");
    require(set.find("code.debug")->has_trigger() && set.find("code.debug")->has_text(), "hybrid");
    require(set.find("tidak_ada") == nullptr, "find null");

    auto throws = [](const char* json) {
        try { parse_definitions(json); return false; }
        catch (const std::exception&) { return true; }
    };
    require(throws(R"({"intents":[{"key":"a","examples":["x"]},{"key":"a","examples":["y"]}]})"),
            "key duplikat harus ditolak");
    require(throws(R"({"intents":[{"key":"a","trigger":{"conditions":[{"key":"k","op":"salah","value":1}]}}]})"),
            "op tidak dikenal harus ditolak");
    require(throws(R"({"intents":[{"key":"a"}]})"),
            "intent tanpa examples & trigger harus ditolak");
}

void test_trigger_ops() {
    SystemState s;
    s.set("usage", 95.0f);
    s.set("mode", "chat");
    s.set("note", "hello world");

    require(evaluate_condition({"usage", StateOp::Gt, "80"}, s), "gt numerik");
    require(!evaluate_condition({"usage", StateOp::Lt, "80"}, s), "lt numerik");
    require(evaluate_condition({"mode", StateOp::Eq, "chat"}, s), "eq string");
    require(evaluate_condition({"mode", StateOp::Contains, "ha"}, s), "contains");
    require(evaluate_condition({"mode", StateOp::Exists, ""}, s), "exists");
    require(evaluate_condition({"absen", StateOp::NotExists, ""}, s), "not_exists");
    require(!evaluate_condition({"mode", StateOp::Gt, "1"}, s), "gt pada non-numerik = false");

    StateTrigger any;
    any.match_any = true;
    any.conditions = {{"usage", StateOp::Lt, "10"}, {"mode", StateOp::Eq, "chat"}};
    require(evaluate_trigger(any, s), "match_any");
    any.match_any = false;
    require(!evaluate_trigger(any, s), "match_all");
    require(!evaluate_trigger(StateTrigger{}, s), "trigger kosong = false");
}

void test_classifier_build_and_classify() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentClassifier c(adapter, make_defs());

    std::string err;
    require(c.build_prototypes(&err), "build_prototypes: " + err);
    require(c.prototype_count() == 3, "3 text intent");

    auto m = c.classify("halo halo", 3);
    require(!m.empty() && m[0].key == "greeting", "greeting teratas");
    require(m[0].accepted, "greeting accepted");
    require(m[0].score > m[1].score, "sorted desc");

    auto m2 = c.classify("apa bagaimana kenapa", 1);
    require(m2.size() == 1 && m2[0].key == "question", "top_k=1 question");

    adapter->fail_embed = true;
    require(c.classify("halo", 3).empty(), "embed gagal → {}");
}

void test_prototype_persistence(const TempDir& tmp) {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentClassifier c1(adapter, make_defs());
    require(c1.build_prototypes(), "build");

    const auto path = (tmp.path / "proto.bin").string();
    require(c1.save_prototypes(path), "save");

    IntentClassifier c2(adapter, make_defs());
    require(c2.load_prototypes(path), "load fingerprint cocok");
    require(c2.classify("halo", 1)[0].key == "greeting", "hasil konsisten");

    adapter->fp = "mock-v2"; // identitas berubah → cache harus invalid
    IntentClassifier c3(adapter, make_defs());
    require(!c3.load_prototypes(path), "fingerprint mismatch harus ditolak");
}

void test_callback_prefix_mrl_and_cache(const TempDir& tmp) {
    std::vector<std::string> inputs;
    auto adapter = std::make_shared<CallbackEmbeddingAdapter>(4, "callback-4d-v1",
        [&](const std::string& text) {
            inputs.push_back(text);
            if (text.find("debug") != std::string::npos) return std::vector<float>{0.6f, 0.8f, 0.9f, 0.1f};
            return std::vector<float>{0.8f, 0.6f, 0.1f, 0.9f};
        });
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"({
      "version":5,"phase_1_classify":{"defaults":{"threshold":0.9},
        "calibration":{"centering":false,"example_prefix":"example: {text}","query_prefix":"query: ","mrl_dimension":2},
        "intents":[{"key":"code","examples":["debug code"]},{"key":"greeting","examples":["hello"]}]}}
    )"));
    IntentClassifier classifier(adapter, defs);
    require(classifier.build_prototypes(), "callback prototype build");
    require(inputs.front() == "example: debug code", "template example prefix applied");
    inputs.clear();
    const auto matches = classifier.classify("debug", 2);
    require(!inputs.empty() && inputs.front() == "query: debug", "direct query prefix applied");
    require(!matches.empty() && matches.front().key == "code" && matches.front().score > 0.99f,
            "MRL truncation and normalization");
    const std::string path = (tmp.path / "callback-mrl.bin").string();
    require(classifier.save_prototypes(path), "save MRL cache");
    IntentClassifier reload(adapter, defs);
    require(reload.load_prototypes(path), "load matching MRL cache");
    auto changed = std::make_shared<IntentDefinitionSet>(*defs);
    changed->calibration.query_prefix = "other: ";
    IntentClassifier mismatch(adapter, changed);
    require(!mismatch.load_prototypes(path), "prefix change invalidates cache");
}

void test_enricher_default_and_custom() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "intents": [
        { "key": "alpha", "examples": ["a"], "threshold": 0,
          "state_enrichment": {
            "out.key": "{key}", "out.from_state": "{state.x}", "shared": "alpha" } },
        { "key": "beta", "examples": ["b"], "threshold": 0,
          "state_enrichment": { "shared": "beta" } }
      ]
    })JSON"));

    StateEnricher e(defs);
    SystemState base;
    base.set("x", 42);
    base.set("shared", "base-wins");

    IntentMatch a; a.key = "alpha"; a.score = 0.9f; a.accepted = true;
    IntentMatch b; b.key = "beta";  b.score = 0.8f; b.accepted = true;

    auto out = e.enrich({a, b}, base);
    require(out.get_string("intent.primary") == "alpha", "diagnostik primary");
    require(out.get_bool("intent.has.beta"), "diagnostik has");
    require(out.get_string("out.key") == "alpha", "placeholder {key}");
    require(out.get_string("out.from_state") == "42", "placeholder {state.x}");
    require(out.get_string("shared") == "base-wins", "base tidak di-overwrite");

    // Tanpa nilai base: skor tertinggi menang
    auto out2 = e.enrich({a, b}, SystemState{});
    require(out2.get_string("shared") == "alpha", "skor tertinggi menang");

    // Custom berjalan setelah default, boleh overwrite
    e.set_enricher([](const std::vector<IntentMatch>&, const SystemState&, SystemState& o) {
        o.set("shared", "custom");
        o.set("custom.ran", true);
    });
    auto out3 = e.enrich({a}, SystemState{});
    require(out3.get_string("shared") == "custom", "custom overwrite");
    require(out3.get_bool("custom.ran"), "custom dipanggil");
    require(out3.has("intent.primary"), "default tetap jalan sebelum custom");

    e.set_default_enabled(false);
    auto out4 = e.enrich({a}, SystemState{});
    require(!out4.has("intent.primary"), "default dimatikan");
    require(out4.get_string("shared") == "custom", "custom tetap jalan");
}

void test_recognizer_text_only() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, make_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "halo halo";
    auto res = r.process(q);
    require(res.ok() && res.mode == "text", "mode text");
    require(res.primary_intent == "greeting", "primary greeting");
    require(res.state.get_bool("hint.greet"), "enrichment greeting");
    require(res.state_matches.empty(), "tanpa state → tanpa trigger");
}

void test_recognizer_state_only() {
    IntentRecognizer r(nullptr, make_defs()); // tanpa adapter!
    require(r.build_prototypes() == false, "text intent butuh adapter");
    // Tetap bisa proses state-only:
    IntentQuery q;
    q.state.set("context_usage_percent", 95.0f);
    auto res = r.process(q);
    require(res.ok() && res.mode == "state", "mode state");
    require(res.primary_intent == "context_pressure", "primary dari state");
    require(res.confidence == 1.0f, "skor trigger = 1.0");
    require(res.state.get_bool("hint.brevity"), "enrichment state");
}

void test_recognizer_hybrid_gate() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, make_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "debug bug error kode";
    q.state.set("mode", "chat"); // gate TERTUTUP
    auto res = r.process(q);
    require(res.mode == "hybrid", "mode hybrid");
    require(!res.matches.empty() && res.matches[0].key == "code.debug", "kandidat code");
    require(!res.matches[0].accepted, "gate tertutup → rejected");
    require(res.primary_intent.empty(), "tidak ada primary");

    q.state.set("mode", "code"); // gate TERBUKA
    auto res2 = r.process(q);
    require(res2.matches[0].accepted, "gate terbuka → accepted");
    require(res2.matches[0].source == IntentSource::Hybrid, "source hybrid");
    require(res2.primary_intent == "code.debug", "primary code.debug");
    require(res2.state.get_string("procedure") == "debug_protocol", "enrichment hybrid");
}

void test_recognizer_not_ready_and_disabled() {
    auto adapter = std::make_shared<MockAdapter>(); // belum initialize
    IntentRecognizer r(adapter, make_defs());

    IntentQuery q;
    q.text = "halo";
    q.state.set("context_usage_percent", 95.0f);
    auto res = r.process(q);
    require(res.status == IntentStatus::NotReady, "adapter belum siap → NotReady");
    require(res.state_matches.size() == 1, "jalur state tetap bekerja");

    r.set_enabled(false);
    auto res2 = r.process(q);
    require(res2.status == IntentStatus::Disabled && !res2.enabled, "disabled");
    require(res2.matches.empty() && res2.state_matches.empty(), "disabled: kosong");
    require(res2.state.get_float("context_usage_percent") > 94.0f, "state passthrough");
}

} // namespace

int main() {
    struct Case { const char* name; std::function<void(const TempDir&)> fn; };
    const std::vector<Case> suite = {
        {"system_state typed",            [](const TempDir&) { test_system_state(); }},
        {"definitions parse & validate",  [](const TempDir&) { test_definitions_parse_and_validate(); }},
        {"trigger ops",                   [](const TempDir&) { test_trigger_ops(); }},
        {"classifier build & classify",   [](const TempDir&) { test_classifier_build_and_classify(); }},
        {"prototype persistence",         [](const TempDir& t) { test_prototype_persistence(t); }},
        {"callback adapter, prefixes & MRL", [](const TempDir& t) { test_callback_prefix_mrl_and_cache(t); }},
        {"enricher default & custom",     [](const TempDir&) { test_enricher_default_and_custom(); }},
        {"recognizer text-only",          [](const TempDir&) { test_recognizer_text_only(); }},
        {"recognizer state-only",         [](const TempDir&) { test_recognizer_state_only(); }},
        {"recognizer hybrid gate",        [](const TempDir&) { test_recognizer_hybrid_gate(); }},
        {"recognizer not-ready/disabled", [](const TempDir&) { test_recognizer_not_ready_and_disabled(); }},
    };

    TempDir tmp;
    int failed = 0;
    std::cout << "=== INTENT-INJECTOR UNIT TESTS (mock, tanpa model) ===\n";
    for (const auto& c : suite) {
        try {
            c.fn(tmp);
            std::cout << "[PASS] " << c.name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << c.name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
```

## File: submodules/intentio/primitives/intent-recognizer/tests/test_staged_triggers.cpp
```cpp
// Test filter bertahap: trigger berbasis aktivasi intent lain.
#include "consilium/intentio/recognizer/intent_recognizer.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::consilium::intentio;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

class MockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 7; }
    std::string identity_fingerprint() const override { return "mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_) return {};
        std::string t = text;
        std::transform(t.begin(), t.end(), t.begin(), ::tolower);
        static const std::vector<std::vector<std::string>> kw = {
            {"halo", "hai"}, {"apa", "bagaimana", "kenapa"},
            {"debug", "bug", "error", "kode"},
            {"saya katakan", "pesan saya"}, {"jawabanmu"}, {"terima kasih"}
        };
        std::vector<float> v(7, 0.0f);
        bool matched = false;
        for (size_t d = 0; d < kw.size(); ++d) {
            for (const auto& k : kw[d]) {
                if (t.find(k) != std::string::npos) {
                    v[d] += 1.0f;
                    matched = true;
                }
            }
        }
        if (!matched) v[6] = 1.0f;
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kStagedDefs = R"JSON({
  "version": 3,
  "defaults": { "threshold": 0.5, "top_k": 5 },
  "intents": [
    { "key": "domain.rag",
      "examples": ["apa yang saya katakan", "pesan saya"],
      "state_enrichment": { "filter": "coarse" } },
    { "key": "filter.user",
      "trigger": { "conditions": [
        { "source": "intent", "key": "domain.rag", "op": "active" },
        { "key": "role", "op": "eq", "value": "user" } ] },
      "state_enrichment": { "filter": "user" } },
    { "key": "filter.user.strict",
      "trigger": { "conditions": [
        { "source": "intent", "key": "filter.user", "op": "active" },
        { "key": "strict", "op": "eq", "value": "true" } ] },
      "state_enrichment": { "filter": "user-strict" } },
    { "key": "greeting", "examples": ["halo", "hai"], "threshold": 0.8 },
    { "key": "chat.fallback",
      "trigger": { "conditions": [
        { "source": "intent", "key": "greeting", "op": "not_active" },
        { "source": "intent", "key": "domain.rag", "op": "not_active" } ] },
      "state_enrichment": { "procedure": "general_chat" } },
    { "key": "code.debug", "examples": ["debug bug error kode"],
      "trigger": { "conditions": [
        { "source": "intent", "key": "context_pressure", "op": "active" } ] } },
    { "key": "context_pressure",
      "trigger": { "conditions": [ { "key": "usage", "op": "gt", "value": 80 } ] } }
  ]
})JSON";

std::shared_ptr<IntentDefinitionSet> staged_defs() {
    return std::make_shared<IntentDefinitionSet>(parse_definitions(kStagedDefs));
}

bool has_state_match(const IntentResult& r, const std::string& key) {
    for (const auto& m : r.state_matches) if (m.key == key) return true;
    return false;
}

// ---------------------------------------------------------------------------
void test_staged_chain_and_enrichment_precedence() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build prototypes");

    IntentQuery q;
    q.text = "apa yang saya katakan";
    q.state.set("role", "user");
    q.state.set("strict", true);
    auto res = r.process(q);

    require(res.ok(), "status ok");
    require(res.primary_intent == "domain.rag", "primary tetap intent teks");
    require(has_state_match(res, "filter.user"), "tahap 1 fires");
    require(has_state_match(res, "filter.user.strict"), "tahap 2 fires");
    require(!has_state_match(res, "chat.fallback"), "fallback tidak fires");
    require(res.state_matches.front().key == "filter.user.strict",
            "state_matches terdalam dulu");
    require(res.max_stage == 2, "max_stage = 2");
    require(res.state.get_string("filter") == "user-strict",
            "refinement tahap dalam menimpa nilai kasar");
    require(res.state.get_string("intent.primary") == "domain.rag",
            "diagnostik primary konsisten");
}

void test_stage_gates_close_when_dependency_inactive() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "apa yang saya katakan";
    q.state.set("role", "assistant"); // gate tahap 1 tertutup
    q.state.set("strict", true);
    auto res = r.process(q);

    require(!has_state_match(res, "filter.user"), "tahap 1 tidak fires");
    require(!has_state_match(res, "filter.user.strict"), "tahap 2 ikut tidak fires");
    require(res.state.get_string("filter") == "coarse", "nilai kasar bertahan");
    require(res.max_stage == 0, "tidak ada stage dalam yang accepted");
}

void test_not_active_fallback() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build");

    IntentQuery greet;
    greet.text = "halo";
    auto rg = r.process(greet);
    require(rg.primary_intent == "greeting", "greeting accepted");
    require(!has_state_match(rg, "chat.fallback"), "fallback tertutup saat greeting aktif");

    IntentQuery unknown;
    unknown.text = "zzz tidak dikenal";
    auto ru = r.process(unknown);
    require(has_state_match(ru, "chat.fallback"), "fallback fires saat semua tidak aktif");
    require(ru.primary_intent == "chat.fallback", "primary jatuh ke state match");
    require(ru.state.get_string("procedure") == "general_chat", "enrichment fallback");
}

void test_hybrid_gate_from_state_intent() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "debug bug error kode";
    q.state.set("usage", 95.0f);
    auto hot = r.process(q);
    require(!hot.matches.empty() && hot.matches[0].key == "code.debug", "kandidat code");
    require(hot.matches[0].accepted, "hybrid fires saat pressure aktif");
    require(hot.matches[0].source == IntentSource::Hybrid, "source hybrid");
    require(hot.matches[0].stage == 1, "stage hybrid = 1");

    q.state.set("usage", 10.0f);
    auto cold = r.process(q);
    require(!cold.matches[0].accepted, "hybrid tertutup saat pressure tidak aktif");
}

void test_min_score_gate() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 3,
      "defaults": { "threshold": 0.5, "top_k": 3 },
      "intents": [
        { "key": "greeting", "examples": ["halo", "hai"] },
        { "key": "greet.high",
          "trigger": { "conditions": [
            { "source": "intent", "key": "greeting", "op": "active", "min_score": 0.95 } ] },
          "state_enrichment": { "high": "true" } }
      ]
    })JSON"));

    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build");

    IntentQuery strong; strong.text = "halo";
    auto rs = r.process(strong);
    require(rs.primary_intent == "greeting" && rs.confidence > 0.95f, "skor kuat");
    require(has_state_match(rs, "greet.high"), "min_score terpenuhi");

    IntentQuery weak; weak.text = "halo apa";
    auto rw = r.process(weak);
    require(rw.primary_intent == "greeting", "greeting tetap accepted");
    require(rw.confidence < 0.95f, "skor lebih lemah");
    require(!has_state_match(rw, "greet.high"), "min_score menutup gate");
}

void test_validation_rejects_bad_graphs() {
    auto throws = [](const char* j) {
        try { parse_definitions(j); return false; }
        catch (const std::exception&) { return true; }
    };
    require(throws(R"({"intents":[
        {"key":"a","trigger":{"conditions":[{"source":"intent","key":"b","op":"active"}]}},
        {"key":"b","trigger":{"conditions":[{"source":"intent","key":"a","op":"active"}]}}]})"),
        "siklus harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","trigger":{"conditions":[{"source":"intent","key":"hantu","op":"active"}]}}]})"),
        "referensi tak dikenal harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","examples":["x"],"trigger":{"conditions":[{"source":"intent","key":"a","op":"active"}]}}]})"),
        "referensi diri sendiri harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","examples":["x"]},
        {"key":"b","trigger":{"conditions":[{"source":"intent","key":"a","op":"eq","value":"1"}]}}]})"),
        "op state pada source intent harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","trigger":{"conditions":[{"key":"k","op":"active"}]}}]})"),
        "op active tanpa source intent harus ditolak");

    // v2 tetap valid
    auto v2 = parse_definitions(R"({"version":2,"intents":[{"key":"a","examples":["x"]}]})");
    require(v2.intents.size() == 1 && v2.intents[0].stage == 0, "v2 kompatibel");
}

void test_state_only_overload_treats_intents_inactive() {
    StateTrigger t;
    t.conditions = { TriggerCondition{"greeting", StateOp::NotActive, "", ConditionSource::Intent, 0.0f} };
    SystemState s;
    require(evaluate_trigger(t, s), "tanpa activation map → not_active true");

    ActivationMap act;
    act["greeting"] = IntentActivation{true, 1.0f};
    require(!evaluate_trigger(t, s, act), "dengan aktivasi → not_active false");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"staged chain & enrichment precedence", test_staged_chain_and_enrichment_precedence},
        {"gate tertutup saat dependensi tidak aktif", test_stage_gates_close_when_dependency_inactive},
        {"not_active fallback", test_not_active_fallback},
        {"hybrid gate dari state intent", test_hybrid_gate_from_state_intent},
        {"min_score gate", test_min_score_gate},
        {"validasi graf (siklus/ref/op)", test_validation_rejects_bad_graphs},
        {"overload state-only", test_state_only_overload_treats_intents_inactive},
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR STAGED TRIGGER TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
```

## File: submodules/intentio/primitives/intent-recognizer/CMakeLists.txt
```
add_library(consilium-intentio-recognizer STATIC
    src/text_preprocessor.cpp
    src/intent_classifier.cpp
    src/state_enricher.cpp
    src/intent_recognizer.cpp
    include/consilium/intentio/recognizer/embedding_adapter.hpp
    include/consilium/intentio/recognizer/text_preprocessor.hpp
    include/consilium/intentio/recognizer/intent_classifier.hpp
    include/consilium/intentio/recognizer/state_enricher.hpp
    include/consilium/intentio/recognizer/intent_recognizer.hpp)
add_library(Simulacrum::Consilium::Intentio::Recognizer ALIAS consilium-intentio-recognizer)
target_include_directories(consilium-intentio-recognizer PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-intentio-recognizer PUBLIC Simulacrum::Consilium::Intentio::Types)
target_compile_features(consilium-intentio-recognizer PUBLIC cxx_std_17)
set_target_properties(consilium-intentio-recognizer PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-intentio-recognizer PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
if(CONSILIUM_BUILD_TESTS)
    foreach(_pair IN ITEMS
        "consilium_intentio_recognizer_tests:tests/test_recognizer.cpp"
        "consilium_intentio_staged_tests:tests/test_staged_triggers.cpp"
        "consilium_intentio_multi_filter_tests:tests/test_multi_filter.cpp")
        string(REPLACE ":" ";" _parts "${_pair}")
        list(GET _parts 0 _target)
        list(GET _parts 1 _source)
        add_executable(${_target} ${_source})
        target_link_libraries(${_target} PRIVATE Simulacrum::Consilium::Intentio::Recognizer)
        target_compile_features(${_target} PRIVATE cxx_std_17)
        target_compile_options(${_target} PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
        add_test(NAME ${_target} COMMAND ${_target})
    endforeach()
endif()
```

## File: submodules/intentio/primitives/intentio-types/include/consilium/intentio/types/intent_definition.hpp
```cpp
#pragma once

#include "consilium/intentio/types/intent_types.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::consilium::intentio {

enum class ConditionSource { State, Intent };
enum class StateOp { Exists, NotExists, Eq, Ne, Gt, Ge, Lt, Le, Contains, Active, NotActive };
struct TriggerCondition { std::string key; StateOp op = StateOp::Eq; std::string value; ConditionSource source = ConditionSource::State; float min_score = 0.0f; };
using StateCondition = TriggerCondition;
struct StateTrigger { std::vector<TriggerCondition> conditions; bool match_any = false; bool empty() const { return conditions.empty(); } };
struct IntentActivation { bool accepted = false; float score = 0.0f; };
using ActivationMap = std::unordered_map<std::string, IntentActivation>;
bool evaluate_condition(const TriggerCondition&, const SystemState&, const ActivationMap&);
bool evaluate_trigger(const StateTrigger&, const SystemState&, const ActivationMap&);
bool evaluate_condition(const TriggerCondition&, const SystemState&);
bool evaluate_trigger(const StateTrigger&, const SystemState&);

enum class ModulatorSource { Intent, State };
struct IntentModulator {
    ModulatorSource source = ModulatorSource::Intent; std::string key; StateOp state_op = StateOp::Eq;
    std::string state_value; float min_score = 0.0f; bool require_accepted = false;
    float delta = 0.0f, weight = 0.0f; bool same_clause = false;
};
struct CalibrationConfig {
    bool centering = false;
    std::vector<std::string> background_examples;
    std::string example_prefix;
    std::string query_prefix;
    int mrl_dimension = 0;
};
struct ClauseAttentionConfig { bool enabled = false; float temperature = 0.25f, self_weight = 0.75f, min_similarity = 0.25f; bool inherit_cues = true; float min_cue_attention = 0.40f; };
struct IntentDefinition {
    std::string key, role = "domain"; std::vector<std::string> examples, negative_examples;
    float threshold = 0.6f; std::string parent; std::map<std::string, std::string> metadata, state_enrichment;
    StateTrigger trigger; std::vector<IntentModulator> modulators; int stage = 0;
    bool has_text() const { return !examples.empty(); }
    bool has_trigger() const { return !trigger.empty(); }
};
struct IntentDefinitionSet {
    float default_threshold = 0.6f; int default_top_k = 3, modulation_passes = 1;
    bool emit_diagnostics = true; PreprocessingConfig preprocessing; CalibrationConfig calibration;
    ClauseAttentionConfig clause_attention; std::vector<IntentDefinition> intents; std::vector<size_t> evaluation_order;
    const IntentDefinition* find(const std::string&) const;
};
struct DefinitionParseOptions { bool allow_extension_phases = false; };
IntentDefinitionSet parse_definitions(const std::string&, const DefinitionParseOptions& = {});
IntentDefinitionSet load_definitions_from_json(const std::string&, const DefinitionParseOptions& = {});
StateTrigger parse_state_trigger_json(const std::string&, const IntentDefinitionSet* = nullptr, const std::string& = "trigger");

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intentio-types/include/consilium/intentio/types/intent_types.hpp
```cpp
#pragma once

#include <cmath>
#include <cstddef>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::consilium::intentio {

struct SystemState {
    std::unordered_map<std::string, std::string> data;
    void set(const std::string& k, const char* v) { data[k] = v ? v : ""; }
    void set(const std::string& k, const std::string& v) { data[k] = v; }
    void set(const std::string& k, int v) { data[k] = std::to_string(v); }
    void set(const std::string& k, float v) {
        std::ostringstream o; o.imbue(std::locale::classic()); o << std::setprecision(9) << v; data[k] = o.str();
    }
    void set(const std::string& k, double v) {
        std::ostringstream o; o.imbue(std::locale::classic()); o << std::setprecision(17) << v; data[k] = o.str();
    }
    void set(const std::string& k, bool v) { data[k] = v ? "true" : "false"; }
    std::string get_string(const std::string& k, const std::string& d = "") const {
        auto i = data.find(k); return i != data.end() ? i->second : d;
    }
    int get_int(const std::string& k, int d = 0) const {
        auto i = data.find(k); if (i == data.end()) return d;
        try { size_t n = 0; int v = std::stoi(i->second, &n); return n == i->second.size() ? v : d; } catch (...) { return d; }
    }
    float get_float(const std::string& k, float d = 0.0f) const {
        auto i = data.find(k); if (i == data.end()) return d;
        std::istringstream in(i->second); in.imbue(std::locale::classic()); float v = d; char extra = '\0';
        return (in >> v) && !(in >> extra) && std::isfinite(v) ? v : d;
    }
    bool get_bool(const std::string& k, bool d = false) const {
        auto i = data.find(k); if (i == data.end()) return d;
        return i->second == "true" || i->second == "1";
    }
    bool has(const std::string& k) const { return data.find(k) != data.end(); }
};

struct IntentQuery {
    std::string text;
    SystemState state;
    int top_k = 0;
    bool has_text() const { return !text.empty(); }
    bool has_state() const { return !state.data.empty(); }
};
struct ClauseSplitConfig {
    bool enabled = false;
    std::vector<std::string> delimiters = {";", ".", "?", "!", "\n", ","};
    std::vector<std::string> connectors;
    size_t min_clause_chars = 2;
    size_t max_clauses = 6;
    bool include_full_text = true;
};
struct MultiQuestionConfig {
    bool enabled = false;
    std::vector<std::string> question_markers, split_conjunctions, strip_leading_conjunctions;
    bool evaluate_per_unit = true;
};
struct CueRule { std::string key, value; std::vector<std::string> patterns; bool strip_from_clause = false; };
struct PreprocessingConfig { ClauseSplitConfig clause_split; MultiQuestionConfig multi_question; std::vector<CueRule> cues; };

enum class IntentSource { Text, State, Hybrid };
inline const char* intent_source_name(IntentSource s) {
    switch (s) { case IntentSource::Text: return "text"; case IntentSource::State: return "state"; case IntentSource::Hybrid: return "hybrid"; }
    return "unknown";
}
struct ClauseInfo {
    size_t index = 0; std::string raw_text, clean_text; bool is_full_text = false, is_question = false;
    std::map<std::string, std::string> extracted_cues;
};
struct ClauseAttentionLink { size_t source_clause = 0; float similarity = 0.0f, weight = 0.0f; };
struct ScoreAdjustment { std::string source_key, source_type; float delta = 0.0f; };
struct IntentMatch {
    std::string key; float raw_score = 0.0f, base_score = 0.0f, score = 0.0f, threshold = 0.0f;
    bool accepted = false; IntentSource source = IntentSource::Text; std::string role = "domain";
    int matched_clause = -1; std::map<std::string, std::string> metadata;
    std::vector<ScoreAdjustment> adjustments; int stage = 0;
};
struct ClauseIntentResult {
    size_t clause_index = 0, order = 0; std::string raw_text, clean_text; bool is_question = false;
    std::map<std::string, std::string> cues; std::vector<ClauseAttentionLink> attentions;
    std::vector<IntentMatch> matches, state_matches; std::string primary_intent;
    float confidence = 0.0f; SystemState state;
};
enum class IntentStatus { Success, Disabled, NotReady, EmbeddingFailed, Error };
inline const char* intent_status_name(IntentStatus s) {
    switch (s) { case IntentStatus::Success: return "success"; case IntentStatus::Disabled: return "disabled";
    case IntentStatus::NotReady: return "not_ready"; case IntentStatus::EmbeddingFailed: return "embedding_failed";
    case IntentStatus::Error: return "error"; }
    return "unknown";
}
struct IntentResult {
    IntentStatus status = IntentStatus::Success; std::string error_message;
    std::vector<IntentMatch> matches, state_matches; std::vector<ClauseInfo> clauses;
    std::vector<ClauseIntentResult> clause_results; std::string primary_intent; float confidence = 0.0f;
    SystemState state; double elapsed_ms = 0.0; bool enabled = true; std::string mode; int max_stage = 0;
    bool ok() const { return status == IntentStatus::Success; }
};

enum class EmittedKind { Reply, Goal, Directive, ActionRequest, Maintenance, Custom };
inline const char* emitted_kind_name(EmittedKind kind) {
    switch (kind) {
        case EmittedKind::Reply: return "reply";
        case EmittedKind::Goal: return "goal";
        case EmittedKind::Directive: return "directive";
        case EmittedKind::ActionRequest: return "action_request";
        case EmittedKind::Maintenance: return "maintenance";
        case EmittedKind::Custom: return "custom";
    }
    return "custom";
}

enum class EmitPolicyHint { Auto, RequireConfirmation, Deny };
inline const char* emit_policy_hint_name(EmitPolicyHint policy) {
    switch (policy) {
        case EmitPolicyHint::Auto: return "auto";
        case EmitPolicyHint::RequireConfirmation: return "confirm";
        case EmitPolicyHint::Deny: return "deny";
    }
    return "auto";
}

enum class AssociationRelation { Sequence, Attention, Explicit };
inline const char* association_relation_name(AssociationRelation relation) {
    switch (relation) {
        case AssociationRelation::Sequence: return "sequence";
        case AssociationRelation::Attention: return "attention";
        case AssociationRelation::Explicit: return "explicit";
    }
    return "sequence";
}

struct IntentionAssociation {
    std::string target_emitted_id;
    AssociationRelation relation = AssociationRelation::Sequence;
    float weight = 1.0f;
};

struct EmittedIntention {
    std::string emitted_id;
    std::string rule_name;
    EmittedKind kind = EmittedKind::Goal;
    std::string intent_key;
    int source_clause = -1;
    size_t sequence_order = 0;
    int priority = 0;
    float urgency = 0.5f;
    float confidence = 1.0f;
    float importance = 0.5f;
    float social_expectation = 0.5f;
    std::string title, cue_text, topic_id, role;
    std::string directive, target_ref;
    std::string target;
    std::vector<std::string> args;
    std::map<std::string, std::string> named_args;
    EmitPolicyHint policy_hint = EmitPolicyHint::Auto;
    std::map<std::string, std::string> params, metadata;
    std::vector<std::string> depends_on;
    std::vector<IntentionAssociation> associations;
};

struct EmissionBatch {
    std::vector<EmittedIntention> intentions;
    std::vector<std::string> applied_rules, resolved_aliases;
    SystemState state;
    double elapsed_ms = 0.0;
    bool enabled = true;
    bool empty() const { return intentions.empty(); }
};

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intentio-types/src/intent_definition.cpp
```cpp
#include "consilium/intentio/types/intent_definition.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
using json = nlohmann::json;
bool number(const std::string& s, double& out) {
    if (s.empty()) return false;
    std::istringstream in(s); in.imbue(std::locale::classic()); double x=0;
    if (!(in >> std::noskipws >> x) || !in.eof() || !std::isfinite(x)) return false;
    out=x; return true;
}
StateOp parse_op(const std::string& s) {
    if(s=="exists") return StateOp::Exists;
    if(s=="not_exists") return StateOp::NotExists;
    if(s=="eq") return StateOp::Eq;
    if(s=="ne") return StateOp::Ne;
    if(s=="gt") return StateOp::Gt;
    if(s=="ge"||s=="gte") return StateOp::Ge;
    if(s=="lt") return StateOp::Lt;
    if(s=="le"||s=="lte") return StateOp::Le;
    if(s=="contains") return StateOp::Contains;
    if(s=="active") return StateOp::Active;
    if(s=="not_active") return StateOp::NotActive;
    throw std::runtime_error("trigger op tidak dikenal: '"+s+"'");
}
std::string valstr(const json& v) {
    if(v.is_string()) return v.get<std::string>();
    if(v.is_number()||v.is_boolean()) return v.dump();
    throw std::runtime_error("nilai harus string, number, atau boolean");
}
std::map<std::string,std::string> strmap(const json& j,const std::string& ctx) {
    if(!j.is_object())throw std::runtime_error(ctx+" harus object");
    std::map<std::string,std::string> r; for(auto i=j.begin();i!=j.end();++i)r[i.key()]=valstr(i.value()); return r;
}
TriggerCondition condition(const json& j,const std::string& ctx) {
    if(!j.is_object())throw std::runtime_error(ctx+": condition harus object");
    TriggerCondition c; c.key=j.value("key",""); if(c.key.empty())throw std::runtime_error(ctx+": condition tanpa key");
    auto src=j.value("source",std::string("state"));
    if(src=="state")c.source=ConditionSource::State; else if(src=="intent")c.source=ConditionSource::Intent; else throw std::runtime_error(ctx+": source harus state atau intent");
    if(!j.contains("op")||!j["op"].is_string()) throw std::runtime_error(ctx+": condition tanpa op string");
    c.op=parse_op(j["op"].get<std::string>());
    if(c.source==ConditionSource::Intent) {
        if(c.op!=StateOp::Active&&c.op!=StateOp::NotActive)throw std::runtime_error(ctx+": op intent harus active atau not_active");
        if(j.contains("min_score")){if(c.op!=StateOp::Active)throw std::runtime_error(ctx+": min_score hanya valid untuk active"); c.min_score=j["min_score"].get<float>(); if(!std::isfinite(c.min_score)||c.min_score < -1||c.min_score>1)throw std::runtime_error(ctx+": min_score di luar rentang");}
    } else {
        if(c.op==StateOp::Active||c.op==StateOp::NotActive)throw std::runtime_error(ctx+": active/not_active butuh source intent");
        if(c.op!=StateOp::Exists&&c.op!=StateOp::NotExists){if(!j.contains("value"))throw std::runtime_error(ctx+": op butuh value");c.value=valstr(j["value"]);}
    }
    return c;
}
StateTrigger trigger(const json& j,const std::string& ctx) {
    if(!j.is_object()) throw std::runtime_error(ctx+": trigger harus object");
    StateTrigger t;
    auto m=j.value("match",std::string("all")); if(m!="all"&&m!="any")throw std::runtime_error(ctx+": match harus all/any"); t.match_any=m=="any";
    if(!j.contains("conditions")||!j["conditions"].is_array()||j["conditions"].empty())throw std::runtime_error(ctx+": conditions wajib non-empty");
    for(const auto& c:j["conditions"]) t.conditions.push_back(condition(c,ctx));
    return t;
}
void read_strings(const json& j,const char* key,std::vector<std::string>& dst,const std::string& ctx) {
    if(!j.contains(key)) return;
    if(!j[key].is_array()) throw std::runtime_error(ctx+" harus array");
    dst.clear();
    for(const auto& x:j[key]){if(!x.is_string()||x.get<std::string>().empty())throw std::runtime_error(ctx+" harus string non-empty");dst.push_back(x.get<std::string>());}
}
PreprocessingConfig preprocessing(const json& j) {
    if(!j.is_object()) throw std::runtime_error("preprocessing harus object");
    PreprocessingConfig c;
    if(j.contains("clause_split")){const auto& x=j["clause_split"];if(!x.is_object())throw std::runtime_error("clause_split harus object");
        c.clause_split.enabled=x.value("enabled",false); c.clause_split.min_clause_chars=x.value("min_clause_chars",size_t{2}); c.clause_split.max_clauses=x.value("max_clauses",size_t{6}); c.clause_split.include_full_text=x.value("include_full_text",true);
        read_strings(x,"delimiters",c.clause_split.delimiters,"delimiters");read_strings(x,"connectors",c.clause_split.connectors,"connectors");}
    if(j.contains("multi_question")){const auto& x=j["multi_question"];if(!x.is_object())throw std::runtime_error("multi_question harus object");
        c.multi_question.enabled=x.value("enabled",false);c.multi_question.evaluate_per_unit=x.value("evaluate_per_unit",true);
        read_strings(x,"question_markers",c.multi_question.question_markers,"question_markers");read_strings(x,"split_conjunctions",c.multi_question.split_conjunctions,"split_conjunctions");read_strings(x,"strip_leading_conjunctions",c.multi_question.strip_leading_conjunctions,"strip_leading_conjunctions");}
    if(j.contains("cues")){if(!j["cues"].is_array())throw std::runtime_error("cues harus array");for(const auto& x:j["cues"]){if(!x.is_object())throw std::runtime_error("cue harus object");CueRule r;r.key=x.value("key","");if(r.key.empty()||!x.contains("value"))throw std::runtime_error("cue butuh key/value");r.value=valstr(x["value"]);r.strip_from_clause=x.value("strip_from_clause",false);if(!x.contains("patterns")||!x["patterns"].is_array()||x["patterns"].empty())throw std::runtime_error("cue patterns wajib non-empty");for(const auto&p:x["patterns"]){if(!p.is_string()||p.get<std::string>().empty())throw std::runtime_error("cue pattern tidak valid");r.patterns.push_back(p.get<std::string>());}c.cues.push_back(std::move(r));}}
    return c;
}
ClauseAttentionConfig attention(const json& j) {
    if(!j.is_object()) throw std::runtime_error("clause_attention harus object");
    ClauseAttentionConfig c;
    c.enabled=j.value("enabled",false);c.temperature=j.value("temperature",.25f);c.self_weight=j.value("self_weight",.75f);c.min_similarity=j.value("min_similarity",.25f);c.inherit_cues=j.value("inherit_cues",true);c.min_cue_attention=j.value("min_cue_attention",.4f);
    if(!std::isfinite(c.temperature)||c.temperature<=0||!std::isfinite(c.self_weight)||c.self_weight<0||c.self_weight>1||!std::isfinite(c.min_similarity)||c.min_similarity < -1||c.min_similarity>1||!std::isfinite(c.min_cue_attention)||c.min_cue_attention<0||c.min_cue_attention>1) throw std::runtime_error("clause_attention parameter di luar rentang");
    return c;
}
IntentModulator modulator(const json& j,const std::string& ctx) {
    if(!j.is_object()) throw std::runtime_error(ctx+": modulator harus object");
    IntentModulator m;m.key=j.value("key","");if(m.key.empty())throw std::runtime_error(ctx+": modulator tanpa key");
    auto s=j.value("source",std::string("intent"));if(s=="intent")m.source=ModulatorSource::Intent;else if(s=="state")m.source=ModulatorSource::State;else throw std::runtime_error(ctx+": source invalid");
    m.min_score=j.value("min_score",0.f);m.require_accepted=j.value("require_accepted",false);m.delta=j.value("delta",0.f);m.weight=j.value("weight",0.f);m.same_clause=j.value("same_clause",false);
    if(!std::isfinite(m.min_score)||m.min_score < -1||m.min_score>1||!std::isfinite(m.delta)||!std::isfinite(m.weight))throw std::runtime_error(ctx+": nilai numerik invalid");
    if(m.source==ModulatorSource::State){m.state_op=j.contains("op")?parse_op(j["op"].get<std::string>()):StateOp::Eq;if(m.state_op!=StateOp::Exists&&m.state_op!=StateOp::NotExists){if(!j.contains("value"))throw std::runtime_error(ctx+": state modulator butuh value");m.state_value=valstr(j["value"]);}}
    return m;
}
void graph(IntentDefinitionSet& set) {
    const size_t n=set.intents.size();std::unordered_map<std::string,size_t> ix;for(size_t i=0;i<n;++i)ix.emplace(set.intents[i].key,i);
    std::vector<std::set<size_t>> deps(n);std::vector<std::vector<size_t>> rev(n);std::vector<size_t> indeg(n,0);
    for(size_t i=0;i<n;++i){for(const auto&m:set.intents[i].modulators)if(m.source==ModulatorSource::Intent){if(!ix.count(m.key)||ix[m.key]==i)throw std::runtime_error("modulator mereferensikan intent tidak valid: "+m.key);}
        for(const auto& c:set.intents[i].trigger.conditions)if(c.source==ConditionSource::Intent){auto it=ix.find(c.key);if(it==ix.end()||it->second==i)throw std::runtime_error("referensi intent tidak valid: "+c.key);if(deps[i].insert(it->second).second){rev[it->second].push_back(i);++indeg[i];}}}
    std::set<size_t> ready;for(size_t i=0;i<n;++i)if(indeg[i]==0)ready.insert(i);std::vector<size_t> order;std::vector<int> stages(n,0);
    while(!ready.empty()){size_t i=*ready.begin();ready.erase(ready.begin());order.push_back(i);for(size_t d:deps[i])stages[i]=std::max(stages[i],stages[d]+1);for(size_t r:rev[i])if(--indeg[r]==0)ready.insert(r);}
    if(order.size()!=n) throw std::runtime_error("dependensi intent siklik");
    for(size_t i=0;i<n;++i) set.intents[i].stage=stages[i];
    set.evaluation_order=std::move(order);
}
IntentDefinitionSet parse_v5(const json& j,const DefinitionParseOptions& opts) {
    for(auto i=j.begin();i!=j.end();++i){bool core=i.key()=="version"||i.key()=="phase_0_preprocess"||i.key()=="phase_1_classify"||i.key()=="phase_2_modulate"||i.key()=="phase_3_triggers"||i.key()=="phase_4_enrich";bool ext=opts.allow_extension_phases&&i.key()=="phase_5_emit";if(!core&&!ext)throw std::runtime_error("version 5: field root tidak dikenal '"+i.key()+"'");}
    IntentDefinitionSet s;s.calibration.centering=true;
    if(j.contains("phase_0_preprocess"))s.preprocessing=preprocessing(j["phase_0_preprocess"]);
    std::unordered_map<std::string,size_t> ix;std::set<std::string> base;
    if(j.contains("phase_1_classify")){const auto&p=j["phase_1_classify"];if(!p.is_object())throw std::runtime_error("phase_1_classify harus object");for(const char* forbidden:{"trigger","rules","gates","derived","by_intent","modulators"})if(p.contains(forbidden))throw std::runtime_error(std::string("phase_1_classify tidak boleh berisi '")+forbidden+"'");
        if(p.contains("defaults")){auto d=p["defaults"];if(!d.is_object())throw std::runtime_error("defaults harus object");if(d.contains("modulation_passes"))throw std::runtime_error("modulation_passes harus di phase_2_modulate");s.default_threshold=d.value("threshold",.6f);s.default_top_k=d.value("top_k",3);}
        if(!std::isfinite(s.default_threshold)||s.default_threshold < -1||s.default_threshold>1||s.default_top_k<1)throw std::runtime_error("classify defaults invalid");
        if(p.contains("calibration")){auto c=p["calibration"];if(!c.is_object())throw std::runtime_error("calibration harus object");s.calibration.centering=c.value("centering",true);read_strings(c,"background_examples",s.calibration.background_examples,"background_examples");
            if(c.contains("example_prefix")){if(!c["example_prefix"].is_string())throw std::runtime_error("calibration.example_prefix harus string");s.calibration.example_prefix=c["example_prefix"].get<std::string>();}
            if(c.contains("query_prefix")){if(!c["query_prefix"].is_string())throw std::runtime_error("calibration.query_prefix harus string");s.calibration.query_prefix=c["query_prefix"].get<std::string>();}
            if(c.contains("mrl_dimension")){if(!c["mrl_dimension"].is_number_integer())throw std::runtime_error("calibration.mrl_dimension harus integer");s.calibration.mrl_dimension=c["mrl_dimension"].get<int>();if(s.calibration.mrl_dimension<0)throw std::runtime_error("calibration.mrl_dimension harus >= 0");}}
        if(p.contains("clause_attention"))s.clause_attention=attention(p["clause_attention"]);
        if(p.contains("intents")){if(!p["intents"].is_array())throw std::runtime_error("intents harus array");for(const auto&x:p["intents"]){IntentDefinition d;d.key=x.value("key","");if(d.key.empty()||ix.count(d.key))throw std::runtime_error("intent key kosong/duplikat");for(const char* forbidden:{"trigger","modulators","state_enrichment"})if(x.contains(forbidden))throw std::runtime_error(d.key+": field classify terlarang");if(!x.contains("examples")||!x["examples"].is_array()||x["examples"].empty())throw std::runtime_error(d.key+": examples wajib non-empty");for(const auto&e:x["examples"]){if(!e.is_string()||e.get<std::string>().empty())throw std::runtime_error("example tidak valid");d.examples.push_back(e.get<std::string>());}if(x.contains("negative_examples"))read_strings(x,"negative_examples",d.negative_examples,"negative_examples");d.role=x.value("role",std::string("domain"));d.parent=x.value("parent",std::string());d.threshold=x.value("threshold",s.default_threshold);if(!std::isfinite(d.threshold)||d.threshold < -1||d.threshold>1)throw std::runtime_error("threshold invalid");if(x.contains("metadata"))d.metadata=strmap(x["metadata"],"metadata");ix[d.key]=s.intents.size();base.insert(d.key);s.intents.push_back(std::move(d));}}}
    if(j.contains("phase_3_triggers")){const auto&p=j["phase_3_triggers"];if(!p.is_object())throw std::runtime_error("phase_3_triggers harus object");if(p.contains("gates")){if(!p["gates"].is_array())throw std::runtime_error("gates harus array");for(const auto&g:p["gates"]){auto k=g.value("target",std::string());auto it=ix.find(k);if(it==ix.end()||!base.count(k))throw std::runtime_error("gate target tidak dikenal: "+k);s.intents[it->second].trigger=trigger(g,"gate "+k);}}
        if(p.contains("derived")){if(!p["derived"].is_array())throw std::runtime_error("derived harus array");for(const auto&x:p["derived"]){IntentDefinition d;d.key=x.value("key","");if(d.key.empty()||ix.count(d.key))throw std::runtime_error("derived key kosong/duplikat");d.trigger=trigger(x,"derived "+d.key);d.role=x.value("role",std::string("state"));d.parent=x.value("parent",std::string());d.threshold=0;if(x.contains("metadata"))d.metadata=strmap(x["metadata"],"metadata");ix[d.key]=s.intents.size();s.intents.push_back(std::move(d));}}}
    if(j.contains("phase_2_modulate")){const auto&p=j["phase_2_modulate"];if(!p.is_object())throw std::runtime_error("phase_2_modulate harus object");s.modulation_passes=p.value("passes",1);if(s.modulation_passes<1||s.modulation_passes>5)throw std::runtime_error("passes harus [1,5]");if(p.contains("rules")){if(!p["rules"].is_array())throw std::runtime_error("rules harus array");for(const auto&r:p["rules"]){if(!r.contains("from")||!r.contains("to"))throw std::runtime_error("rule butuh from/to");auto m=modulator(r["from"],"rule");m.delta=r.value("delta",0.f);m.weight=r.value("weight",0.f);m.same_clause=r.value("same_clause",false);std::vector<std::string> ts;if(r["to"].is_string())ts.push_back(r["to"].get<std::string>());else if(r["to"].is_array())for(const auto&t:r["to"])ts.push_back(t.get<std::string>());else throw std::runtime_error("to harus string/array");for(const auto&t:ts){if(!base.count(t))throw std::runtime_error("modulation target harus intent classify: "+t);s.intents[ix[t]].modulators.push_back(m);}}}}
    if(j.contains("phase_4_enrich")){const auto&p=j["phase_4_enrich"];if(!p.is_object())throw std::runtime_error("phase_4_enrich harus object");s.emit_diagnostics=p.value("emit_diagnostics",true);if(p.contains("by_intent")){if(!p["by_intent"].is_object())throw std::runtime_error("by_intent harus object");for(auto i=p["by_intent"].begin();i!=p["by_intent"].end();++i){auto it=ix.find(i.key());if(it==ix.end())throw std::runtime_error("intent enrich tidak dikenal");s.intents[it->second].state_enrichment=strmap(i.value(),"enrichment");}}}
    if(s.intents.empty()) throw std::runtime_error("version 5 perlu intent");
    graph(s);
    return s;
}
}
bool evaluate_condition(const TriggerCondition& c,const SystemState& s,const ActivationMap& a) {
    if(c.source==ConditionSource::Intent){auto i=a.find(c.key);bool ok=i!=a.end()&&i->second.accepted;if(c.op==StateOp::Active)return ok&&i->second.score>=c.min_score;if(c.op==StateOp::NotActive)return !ok;return false;}
    bool has=s.has(c.key);if(c.op==StateOp::Exists)return has;if(c.op==StateOp::NotExists)return !has;if(!has)return c.op==StateOp::Ne;
    auto v=s.get_string(c.key);double x=0,y=0;bool nums=number(v,x)&&number(c.value,y);
    switch(c.op){case StateOp::Eq:return nums?x==y:v==c.value;case StateOp::Ne:return nums?x!=y:v!=c.value;case StateOp::Gt:return nums&&x>y;case StateOp::Ge:return nums&&x>=y;case StateOp::Lt:return nums&&x<y;case StateOp::Le:return nums&&x<=y;case StateOp::Contains:return v.find(c.value)!=std::string::npos;default:return false;}
}
bool evaluate_trigger(const StateTrigger&t,const SystemState&s,const ActivationMap&a){if(t.empty())return false;if(t.match_any){for(const auto&c:t.conditions)if(evaluate_condition(c,s,a))return true;return false;}for(const auto&c:t.conditions)if(!evaluate_condition(c,s,a))return false;return true;}
bool evaluate_condition(const TriggerCondition&c,const SystemState&s){static const ActivationMap a;return evaluate_condition(c,s,a);}
bool evaluate_trigger(const StateTrigger&t,const SystemState&s){static const ActivationMap a;return evaluate_trigger(t,s,a);}
const IntentDefinition* IntentDefinitionSet::find(const std::string& k)const{for(const auto&d:intents)if(d.key==k)return &d;return nullptr;}
StateTrigger parse_state_trigger_json(const std::string& text,const IntentDefinitionSet* defs,const std::string& ctx){auto t=trigger(json::parse(text),ctx);if(defs)for(const auto&c:t.conditions)if(c.source==ConditionSource::Intent&&!defs->find(c.key))throw std::runtime_error(ctx+": intent tidak dikenal '"+c.key+"'");return t;}
IntentDefinitionSet parse_definitions(const std::string& text,const DefinitionParseOptions& opts){auto j=json::parse(text);if(!j.is_object())throw std::runtime_error("root harus object");int v=j.value("version",3);if(v==5)return parse_v5(j,opts);if(v<2||v>4)throw std::runtime_error("version skema harus 2, 3, 4, atau 5");IntentDefinitionSet s;s.calibration.centering=v>=4;
    if(j.contains("defaults")){auto d=j["defaults"];s.default_threshold=d.value("threshold",.6f);s.default_top_k=d.value("top_k",3);s.modulation_passes=d.value("modulation_passes",1);}if(!std::isfinite(s.default_threshold)||s.default_threshold < -1||s.default_threshold>1||s.default_top_k<1||s.modulation_passes<1||s.modulation_passes>5)throw std::runtime_error("defaults invalid");
    if(j.contains("preprocessing")) s.preprocessing=preprocessing(j["preprocessing"]);
    if(j.contains("calibration")){auto c=j["calibration"];if(!c.is_object())throw std::runtime_error("calibration harus object");s.calibration.centering=c.value("centering",s.calibration.centering);if(c.contains("background_examples"))read_strings(c,"background_examples",s.calibration.background_examples,"background_examples");
        if(c.contains("example_prefix")){if(!c["example_prefix"].is_string())throw std::runtime_error("calibration.example_prefix harus string");s.calibration.example_prefix=c["example_prefix"].get<std::string>();}
        if(c.contains("query_prefix")){if(!c["query_prefix"].is_string())throw std::runtime_error("calibration.query_prefix harus string");s.calibration.query_prefix=c["query_prefix"].get<std::string>();}
        if(c.contains("mrl_dimension")){if(!c["mrl_dimension"].is_number_integer())throw std::runtime_error("calibration.mrl_dimension harus integer");s.calibration.mrl_dimension=c["mrl_dimension"].get<int>();if(s.calibration.mrl_dimension<0)throw std::runtime_error("calibration.mrl_dimension harus >= 0");}}
    if(j.contains("clause_attention")) s.clause_attention=attention(j["clause_attention"]);
    if(!j.contains("intents")||!j["intents"].is_array()) throw std::runtime_error("intents array wajib");
    std::set<std::string> keys;
    for(const auto&x:j["intents"]){if(!x.is_object())throw std::runtime_error("intent harus object");IntentDefinition d;d.key=x.value("key","");if(d.key.empty()||!keys.insert(d.key).second)throw std::runtime_error("intent key kosong/duplikat");d.role=x.value("role",std::string("domain"));
        if(x.contains("examples")) read_strings(x,"examples",d.examples,"examples");
        if(x.contains("negative_examples")) read_strings(x,"negative_examples",d.negative_examples,"negative_examples");
        if(x.contains("modulators")){if(!x["modulators"].is_array())throw std::runtime_error("modulators harus array");for(const auto&m:x["modulators"])d.modulators.push_back(modulator(m,d.key));}
        if(x.contains("trigger")) d.trigger=trigger(x["trigger"],d.key);
        if(!d.has_text()&&!d.has_trigger()) throw std::runtime_error(d.key+": examples atau trigger wajib");
        d.threshold=x.value("threshold",d.has_text()?s.default_threshold:0.f);if(!std::isfinite(d.threshold)||d.threshold < -1||d.threshold>1)throw std::runtime_error("threshold invalid");d.parent=x.value("parent",std::string());if(x.contains("metadata"))d.metadata=strmap(x["metadata"],"metadata");if(x.contains("state_enrichment"))d.state_enrichment=strmap(x["state_enrichment"],"state_enrichment");s.intents.push_back(std::move(d));}
    graph(s);return s;}
IntentDefinitionSet load_definitions_from_json(const std::string& path,const DefinitionParseOptions& opts){std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("tidak bisa membuka file definisi: "+path);std::ostringstream ss;ss<<f.rdbuf();try{return parse_definitions(ss.str(),opts);}catch(const std::exception&e){throw std::runtime_error(path+": "+e.what());}}
}
```

## File: submodules/intentio/primitives/intentio-types/tests/test_intentio_types.cpp
```cpp
#include "consilium/intentio/types/intent_definition.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
using namespace simulacrum::consilium::intentio;
namespace {
void require(bool v,const std::string&m){if(!v)throw std::runtime_error("FAIL: "+m);}
void state_accessors(){SystemState s;s.set("n",42);s.set("f",3.5f);s.set("b",true);s.set("t","word");require(s.get_int("n")==42,"int");require(std::abs(s.get_float("f")-3.5f)<1e-5f,"float");require(s.get_bool("b"),"bool");require(s.get_string("t")=="word","string");require(s.get_int("missing",7)==7,"default");}
void v2_v4(){for(int v=2;v<=4;++v){std::string j="{\"version\":"+std::to_string(v)+",\"intents\":[{\"key\":\"x\",\"examples\":[\"hello\"]}]}";auto d=parse_definitions(j);require(d.intents.size()==1,"legacy schema parse");require(d.calibration.centering==(v>=4),"legacy centering");}}
void v5_trigger(){auto d=parse_definitions(R"({"version":5,"phase_1_classify":{"intents":[{"key":"domain.code","examples":["debug bug"]}]},"phase_3_triggers":{"derived":[{"key":"code.strict","conditions":[{"source":"intent","key":"domain.code","op":"active","min_score":0.6},{"source":"state","key":"usage","op":"gt","value":80}]}]},"phase_4_enrich":{"by_intent":{"code.strict":{"mode":"strict"}}},"phase_5_emit":{"enabled":true}})",DefinitionParseOptions{true});require(d.intents.size()==2,"v5 definitions");require(d.find("code.strict")->stage==1,"stage");require(d.find("code.strict")->state_enrichment.at("mode")=="strict","enrichment");SystemState s;s.set("usage",90);ActivationMap a{{"domain.code",{true,.8f}}};require(evaluate_trigger(d.find("code.strict")->trigger,s,a),"trigger evaluation");auto t=parse_state_trigger_json(R"({"conditions":[{"source":"intent","key":"domain.code","op":"active"}]})",&d,"test");require(evaluate_trigger(t,s,a),"trigger JSON parse");}
void emission_contract(){EmittedIntention e;e.emitted_id="emit-1";e.kind=EmittedKind::ActionRequest;e.policy_hint=EmitPolicyHint::RequireConfirmation;e.associations.push_back({"emit-0",AssociationRelation::Sequence,1.0f});require(std::string(emitted_kind_name(e.kind))=="action_request","kind name");require(std::string(emit_policy_hint_name(e.policy_hint))=="confirm","policy name");require(std::string(association_relation_name(e.associations.front().relation))=="sequence","association relation");EmissionBatch batch;batch.intentions.push_back(e);require(!batch.empty(),"batch not empty");}
void reject_bad(){bool bad=false;try{(void)parse_state_trigger_json(R"({"conditions":[{"source":"intent","key":"missing","op":"active"}]})",nullptr,"bad");}catch(const std::exception&){bad=true;}require(!bad,"no ref checking without definitions");auto d=parse_definitions(R"({"intents":[{"key":"x","examples":["x"]}]})");bad=false;try{(void)parse_state_trigger_json(R"({"conditions":[{"source":"intent","key":"missing","op":"active"}]})",&d,"bad");}catch(const std::exception&){bad=true;}require(bad,"unknown intent ref rejected");}
void calibration_prefix_mrl(){auto d=parse_definitions(R"({"version":5,"phase_1_classify":{"calibration":{"example_prefix":"title: {text}","query_prefix":"task: query | ","mrl_dimension":256},"intents":[{"key":"x","examples":["text"]}]}})");require(d.calibration.example_prefix=="title: {text}","example prefix parsed");require(d.calibration.query_prefix=="task: query | ","query prefix parsed");require(d.calibration.mrl_dimension==256,"MRL dimension parsed");bool rejected=false;try{(void)parse_definitions(R"({"version":5,"phase_1_classify":{"calibration":{"mrl_dimension":-1},"intents":[{"key":"x","examples":["x"]}]}})");}catch(const std::exception&){rejected=true;}require(rejected,"negative MRL rejected");}
}
int main(){try{state_accessors();v2_v4();v5_trigger();emission_contract();reject_bad();calibration_prefix_mrl();std::cout<<"[PASS] consilium_intentio_types_tests\n";}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}return 0;}
```

## File: submodules/intentio/primitives/intentio-types/CMakeLists.txt
```
add_library(consilium-intentio-types STATIC
    src/intent_definition.cpp
    include/consilium/intentio/types/intent_types.hpp
    include/consilium/intentio/types/intent_definition.hpp)
add_library(Simulacrum::Consilium::Intentio::Types ALIAS consilium-intentio-types)
target_include_directories(consilium-intentio-types PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-intentio-types PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(consilium-intentio-types PUBLIC cxx_std_17)
set_target_properties(consilium-intentio-types PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-intentio-types PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)

if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_intentio_types_tests tests/test_intentio_types.cpp)
    target_link_libraries(consilium_intentio_types_tests PRIVATE Simulacrum::Consilium::Intentio::Types)
    target_compile_features(consilium_intentio_types_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intentio_types_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_intentio_types_tests COMMAND consilium_intentio_types_tests)
endif()
```

## File: submodules/intentio/primitives/intention-emitter/include/consilium/intentio/emitter/emit_config.hpp
```cpp
#pragma once
#include "consilium/intentio/emitter/intention_emitter.hpp"
#include "consilium/intentio/emitter/variable_alias.hpp"
#include "consilium/intentio/types/intent_definition.hpp"
#include "consilium/intentio/types/intent_types.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <vector>
namespace simulacrum::consilium::intentio {
struct EmitRuleSpec {
    std::string name;
    EmittedKind kind=EmittedKind::Goal;
    EmitScope scope=EmitScope::Global;
    int priority=0;
    float urgency=.5f,importance=.5f,social_expectation=.5f;
    std::string intent_key,title_template,cue_text_template,topic_id_template,role_template;
    std::string directive_template,target_ref_template,target_template;
    std::vector<std::string> arg_templates;
    std::map<std::string,std::string> named_arg_templates;
    RulePolicyMode policy_mode=RulePolicyMode::Inherit;
    std::map<std::string,std::string> param_templates,metadata;
    bool link_previous_in_sequence=true,depends_on_previous_clause=false,link_attention=true;
    std::vector<std::string> depends_on_rules;
    StateTrigger trigger;
};
struct EmitPhaseConfig {
    bool configured=false,enabled=true;
    int max_emissions_per_run=16,max_emissions_per_clause=4;
    bool expand_aliases=true;
    size_t max_alias_depth=8;
    EmitPolicyHint default_action_policy=EmitPolicyHint::RequireConfirmation;
    bool link_clause_sequence=true,link_clause_attention=true,write_diagnostics_to_state=true;
    std::vector<AliasDefinition> aliases;
    std::vector<EmitRuleSpec> rules;
};
EmitPhaseConfig parse_emit_phase_json(const std::string&,const IntentDefinitionSet* defs_for_ref_check=nullptr);
EmitPhaseConfig parse_emit_config_from_document(const std::string&,const IntentDefinitionSet* defs_for_ref_check=nullptr);
EmitPhaseConfig load_emit_config_from_json(const std::string&,const IntentDefinitionSet* defs_for_ref_check=nullptr);
void configure_emitter_from_config(IntentionEmitter&,const EmitPhaseConfig&);
}
```

## File: submodules/intentio/primitives/intention-emitter/include/consilium/intentio/emitter/intention_emitter.hpp
```cpp
#pragma once
#include "consilium/intentio/emitter/variable_alias.hpp"
#include "consilium/intentio/types/intent_definition.hpp"
#include "consilium/intentio/types/intent_types.hpp"
#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>
namespace simulacrum::consilium::intentio {
enum class EmitScope { Global, PerClause, PreferPerClause };
inline const char* emit_scope_name(EmitScope s) noexcept { switch(s){case EmitScope::Global:return "global";case EmitScope::PerClause:return "per_clause";case EmitScope::PreferPerClause:return "prefer_per_clause";}return "global"; }
enum class RulePolicyMode { Inherit, Auto, RequireConfirmation, Deny };
inline const char* rule_policy_mode_name(RulePolicyMode p) noexcept { switch(p){case RulePolicyMode::Inherit:return "inherit";case RulePolicyMode::Auto:return "auto";case RulePolicyMode::RequireConfirmation:return "confirm";case RulePolicyMode::Deny:return "deny";}return "inherit"; }
struct EmitterConfig {
    bool enabled=true;
    int max_emissions_per_run=16,max_emissions_per_clause=4;
    bool expand_aliases=true;
    size_t max_alias_depth=8;
    EmitPolicyHint default_action_policy=EmitPolicyHint::RequireConfirmation;
    bool link_clause_sequence=true,link_clause_attention=true,write_diagnostics_to_state=true;
};
struct IntentionRule {
    std::string name;
    EmittedKind kind=EmittedKind::Goal;
    EmitScope scope=EmitScope::Global;
    int priority=0;
    float urgency=.5f,importance=.5f,social_expectation=.5f;
    StateTrigger trigger;
    std::function<bool(const SystemState&,const ActivationMap&)> condition;
    std::string intent_key,title_template,cue_text_template,topic_id_template,role_template;
    std::string directive_template,target_ref_template,target_template;
    std::vector<std::string> arg_templates;
    std::map<std::string,std::string> named_arg_templates;
    RulePolicyMode policy_mode=RulePolicyMode::Inherit;
    std::map<std::string,std::string> param_templates,metadata;
    bool link_previous_in_sequence=true,depends_on_previous_clause=false,link_attention=true;
    std::vector<std::string> depends_on_rules;
    std::function<void(const SystemState&,const ActivationMap&,EmittedIntention&)> customizer;
};
class IntentionEmitter {
public:
    IntentionEmitter();
    explicit IntentionEmitter(EmitterConfig);
    void set_config(const EmitterConfig& c){config_=c;}
    const EmitterConfig& config()const{return config_;}
    void set_enabled(bool v){config_.enabled=v;}
    void set_aliases(VariableAliasRegistry::Ptr);
    VariableAliasRegistry& aliases(){return *aliases_;}
    const VariableAliasRegistry& aliases()const{return *aliases_;}
    void register_alias(std::string,std::string,bool expand_nested=true,std::string description="");
    void register_state_alias(std::string,std::string,std::string default_value="",std::string description="");
    void register_dynamic_alias(std::string,VariableAliasRegistry::DynamicProvider,std::string default_value="",std::string description="");
    void register_rule(IntentionRule);
    void unregister_rule(const std::string&);
    void clear_rules();
    size_t rule_count()const{return rules_.size();}
    bool has_rule(const std::string&)const;
    std::string resolve_template(const std::string&,const SystemState&)const;
    EmissionBatch emit(const IntentResult&)const;
    EmissionBatch emit(const SystemState&,const ActivationMap& activations={})const;
private:
    EmitterConfig config_;
    std::vector<IntentionRule> rules_;
    VariableAliasRegistry::Ptr aliases_;
    void sort_rules();
    EmitPolicyHint effective_policy(const IntentionRule&)const;
    bool rule_matches(const IntentionRule&,const SystemState&,const ActivationMap&)const;
    std::string resolve_text(const std::string&,const SystemState&,std::vector<std::string>&)const;
    EmittedIntention build_emitted(const IntentionRule&,size_t,int,const std::string&,float,const std::string&,const SystemState&,const ActivationMap&,std::vector<std::string>&)const;
};
}
```

## File: submodules/intentio/primitives/intention-emitter/include/consilium/intentio/emitter/variable_alias.hpp
```cpp
#pragma once
#include "consilium/intentio/types/intent_types.hpp"
#include <cstddef>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>
namespace simulacrum::consilium::intentio {
enum class AliasKind { Static, State, Dynamic };
struct AliasDefinition {
    AliasKind kind=AliasKind::Static;
    std::string name,value,default_value;
    bool expand_nested=true;
    std::string description;
    std::function<std::string(const SystemState&)> provider;
};
struct AliasResolveResult {
    std::string text;
    std::vector<std::string> resolved_aliases, unresolved_tokens;
    bool cycle_detected=false, depth_exceeded=false;
};
class VariableAliasRegistry {
public:
    using Ptr=std::shared_ptr<VariableAliasRegistry>;
    using ConstPtr=std::shared_ptr<const VariableAliasRegistry>;
    using DynamicProvider=std::function<std::string(const SystemState&)>;
    void register_alias(std::string,std::string,bool expand_nested=true,std::string description="");
    void register_state_alias(std::string,std::string,std::string default_value="",std::string description="");
    void register_dynamic_alias(std::string,DynamicProvider,std::string default_value="",std::string description="");
    void register_definition(AliasDefinition);
    void unregister_alias(const std::string&);
    void clear();
    bool has_alias(const std::string&) const;
    size_t size() const;
    std::vector<std::string> list_names() const;
    std::string resolve(const std::string&,const SystemState&,size_t max_depth=8) const;
    AliasResolveResult resolve_detailed(const std::string&,const SystemState&,size_t max_depth=8) const;
    void load_from_json_string(const std::string&);
    void load_from_json_file(const std::string&);
private:
    mutable std::shared_mutex rw_mutex_;
    std::unordered_map<std::string,AliasDefinition> aliases_;
    bool find_copy(const std::string&,AliasDefinition&) const;
    std::string resolve_impl(const std::string&,const SystemState&,size_t,size_t,std::vector<std::string>&,AliasResolveResult&) const;
};
}
```

## File: submodules/intentio/primitives/intention-emitter/src/emit_config.cpp
```cpp
#include "consilium/intentio/emitter/emit_config.hpp"
#include <nlohmann/json.hpp>
#include <cctype>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
using json=nlohmann::json;
bool valid_name(const std::string&s){if(s.empty()||s.rfind("state.",0)==0)return false;for(unsigned char c:s)if(!std::isalnum(c)&&c!='_'&&c!='.'&&c!='-')return false;return true;}
std::string scalar(const json&v){if(v.is_string())return v.get<std::string>();if(v.is_number()||v.is_boolean())return v.dump();throw std::runtime_error("value must be string, number, or boolean");}
std::string text_lines(const json&v,const std::string&ctx){if(v.is_string())return v.get<std::string>();if(!v.is_array())throw std::runtime_error(ctx+" must be string or string array");std::string out;for(const auto&x:v){if(!x.is_string())throw std::runtime_error(ctx+" array entries must be strings");if(!out.empty())out+='\n';out+=x.get<std::string>();}return out;}
std::map<std::string,std::string> string_map(const json&j,const std::string&ctx){if(!j.is_object())throw std::runtime_error(ctx+" must be object");std::map<std::string,std::string> o;for(auto i=j.begin();i!=j.end();++i)o[i.key()]=scalar(i.value());return o;}
EmittedKind kind(const std::string&s){if(s=="reply")return EmittedKind::Reply;if(s=="goal")return EmittedKind::Goal;if(s=="directive")return EmittedKind::Directive;if(s=="action_request")return EmittedKind::ActionRequest;if(s=="maintenance")return EmittedKind::Maintenance;if(s=="custom")return EmittedKind::Custom;throw std::runtime_error("invalid emitted kind: "+s);}
EmitScope scope(const std::string&s){if(s=="global")return EmitScope::Global;if(s=="per_clause")return EmitScope::PerClause;if(s=="prefer_per_clause")return EmitScope::PreferPerClause;throw std::runtime_error("invalid emit scope: "+s);}
RulePolicyMode policy(const std::string&s,bool inherit){if(s=="auto")return RulePolicyMode::Auto;if(s=="confirm"||s=="require_confirmation")return RulePolicyMode::RequireConfirmation;if(s=="deny")return RulePolicyMode::Deny;if(inherit&&s=="inherit")return RulePolicyMode::Inherit;throw std::runtime_error("invalid policy_hint: "+s);}
float unit(const json&j,const char*k,float d){if(!j.contains(k))return d;if(!j[k].is_number())throw std::runtime_error(std::string(k)+" must be numeric");float f=j[k].get<float>();if(!std::isfinite(f)||f<0||f>1)throw std::runtime_error(std::string(k)+" out of [0,1]");return f;}
EmitPhaseConfig parse_phase(const json&p,const IntentDefinitionSet*defs){if(!p.is_object())throw std::runtime_error("phase_5_emit must be object");EmitPhaseConfig c;c.configured=true;c.enabled=p.value("enabled",true);c.max_emissions_per_run=p.value("max_emissions_per_run",16);c.max_emissions_per_clause=p.value("max_emissions_per_clause",4);c.expand_aliases=p.value("expand_aliases",true);c.max_alias_depth=p.value("max_alias_depth",size_t{8});c.link_clause_sequence=p.value("link_clause_sequence",true);c.link_clause_attention=p.value("link_clause_attention",true);c.write_diagnostics_to_state=p.value("write_diagnostics_to_state",true);if(c.max_emissions_per_run<0||c.max_emissions_per_clause<0)throw std::runtime_error("emission limits must be nonnegative");if(p.contains("default_action_policy")){auto q=policy(p["default_action_policy"].get<std::string>(),false);c.default_action_policy=q==RulePolicyMode::Auto?EmitPolicyHint::Auto:q==RulePolicyMode::Deny?EmitPolicyHint::Deny:EmitPolicyHint::RequireConfirmation;}
 if(p.contains("aliases")){if(!p["aliases"].is_object())throw std::runtime_error("aliases must be object");for(auto i=p["aliases"].begin();i!=p["aliases"].end();++i){AliasDefinition a;a.name=i.key();if(!valid_name(a.name))throw std::runtime_error("invalid alias name: "+a.name);const auto&v=i.value();if(v.is_string()||v.is_array()){a.kind=AliasKind::Static;a.value=text_lines(v,"alias "+a.name);}else if(v.is_object()){a.description=v.value("description",std::string());if(v.contains("state_key")){if(!v["state_key"].is_string()||v["state_key"].get<std::string>().empty())throw std::runtime_error("state_key must be nonempty string");a.kind=AliasKind::State;a.value=v["state_key"].get<std::string>();a.expand_nested=false;if(v.contains("default"))a.default_value=scalar(v["default"]);}else if(v.contains("value")){a.kind=AliasKind::Static;a.value=text_lines(v["value"],"alias value");a.expand_nested=v.value("expand",true);if(v.contains("default"))a.default_value=scalar(v["default"]);}else throw std::runtime_error("alias requires value or state_key");}else throw std::runtime_error("alias must be string, array, or object");c.aliases.push_back(std::move(a));}}
 if(p.contains("rules")){if(!p["rules"].is_array())throw std::runtime_error("rules must be array");std::set<std::string> names;for(const auto&j:p["rules"]){if(!j.is_object())throw std::runtime_error("rule must be object");EmitRuleSpec r;r.name=j.value("name",std::string());if(r.name.empty()||!names.insert(r.name).second)throw std::runtime_error("missing or duplicate rule name");if(j.contains("kind"))r.kind=kind(j["kind"].get<std::string>());if(j.contains("scope"))r.scope=scope(j["scope"].get<std::string>());r.priority=j.value("priority",0);r.urgency=unit(j,"urgency",.5f);r.importance=unit(j,"importance",.5f);r.social_expectation=unit(j,"social_expectation",.5f);r.intent_key=j.value("intent_key",std::string());if(j.contains("title"))r.title_template=text_lines(j["title"],"title");if(j.contains("cue_text"))r.cue_text_template=text_lines(j["cue_text"],"cue_text");r.topic_id_template=j.value("topic_id",std::string());r.role_template=j.value("role",std::string());r.directive_template=j.value("directive",std::string());r.target_ref_template=j.value("target_ref",std::string());r.target_template=j.value("target",std::string());if(r.kind==EmittedKind::ActionRequest&&r.target_template.empty())throw std::runtime_error("action_request requires target");if(r.kind==EmittedKind::Directive&&r.directive_template.empty())throw std::runtime_error("directive requires directive field");if(!r.directive_template.empty()&&r.directive_template.find('{')==std::string::npos&&r.directive_template!="none"&&r.directive_template!="pause"&&r.directive_template!="resume"&&r.directive_template!="revise"&&r.directive_template!="cancel")throw std::runtime_error("invalid directive value");if(j.contains("args")){if(!j["args"].is_array())throw std::runtime_error("args must be array");for(const auto&x:j["args"])r.arg_templates.push_back(scalar(x));}if(j.contains("named_args"))r.named_arg_templates=string_map(j["named_args"],"named_args");if(j.contains("policy_hint"))r.policy_mode=policy(j["policy_hint"].get<std::string>(),true);if(j.contains("params"))r.param_templates=string_map(j["params"],"params");if(j.contains("metadata"))r.metadata=string_map(j["metadata"],"metadata");r.link_previous_in_sequence=j.value("link_previous_in_sequence",true);r.depends_on_previous_clause=j.value("depends_on_previous_clause",false);r.link_attention=j.value("link_attention",true);if(j.contains("depends_on_rules")){if(!j["depends_on_rules"].is_array())throw std::runtime_error("depends_on_rules must be array");for(const auto&x:j["depends_on_rules"]){if(!x.is_string()||x.get<std::string>().empty())throw std::runtime_error("dependency name must be nonempty string");r.depends_on_rules.push_back(x.get<std::string>());}}if(j.contains("conditions")){json t={{"conditions",j["conditions"]}};if(j.contains("match"))t["match"]=j["match"];r.trigger=parse_state_trigger_json(t.dump(),defs,"emit rule "+r.name);}c.rules.push_back(std::move(r));}for(const auto&r:c.rules)for(const auto&d:r.depends_on_rules)if(d==r.name||!names.count(d))throw std::runtime_error("invalid depends_on_rules reference: "+r.name+" -> "+d);}
 return c;}
}
EmitPhaseConfig parse_emit_phase_json(const std::string&s,const IntentDefinitionSet*d){return parse_phase(json::parse(s),d);}
EmitPhaseConfig parse_emit_config_from_document(const std::string&s,const IntentDefinitionSet*d){auto j=json::parse(s);if(!j.is_object())throw std::runtime_error("emit config root must be object");if(j.contains("phase_5_emit"))return parse_phase(j["phase_5_emit"],d);if(j.contains("version")||j.contains("phase_0_preprocess")||j.contains("phase_1_classify")||j.contains("phase_2_modulate")||j.contains("phase_3_triggers")||j.contains("phase_4_enrich"))return {};return parse_phase(j,d);}
EmitPhaseConfig load_emit_config_from_json(const std::string&path,const IntentDefinitionSet*d){std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("cannot open emit config: "+path);std::ostringstream s;s<<f.rdbuf();try{return parse_emit_config_from_document(s.str(),d);}catch(const std::exception&e){throw std::runtime_error(path+": "+e.what());}}
void configure_emitter_from_config(IntentionEmitter&e,const EmitPhaseConfig&c){if(!c.configured)return;EmitterConfig x;x.enabled=c.enabled;x.max_emissions_per_run=c.max_emissions_per_run;x.max_emissions_per_clause=c.max_emissions_per_clause;x.expand_aliases=c.expand_aliases;x.max_alias_depth=c.max_alias_depth;x.default_action_policy=c.default_action_policy;x.link_clause_sequence=c.link_clause_sequence;x.link_clause_attention=c.link_clause_attention;x.write_diagnostics_to_state=c.write_diagnostics_to_state;e.set_config(x);for(const auto&a:c.aliases)e.aliases().register_definition(a);for(const auto&s:c.rules){IntentionRule r;r.name=s.name;r.kind=s.kind;r.scope=s.scope;r.priority=s.priority;r.urgency=s.urgency;r.importance=s.importance;r.social_expectation=s.social_expectation;r.intent_key=s.intent_key;r.title_template=s.title_template;r.cue_text_template=s.cue_text_template;r.topic_id_template=s.topic_id_template;r.role_template=s.role_template;r.directive_template=s.directive_template;r.target_ref_template=s.target_ref_template;r.target_template=s.target_template;r.arg_templates=s.arg_templates;r.named_arg_templates=s.named_arg_templates;r.policy_mode=s.policy_mode;r.param_templates=s.param_templates;r.metadata=s.metadata;r.link_previous_in_sequence=s.link_previous_in_sequence;r.depends_on_previous_clause=s.depends_on_previous_clause;r.link_attention=s.link_attention;r.depends_on_rules=s.depends_on_rules;r.trigger=s.trigger;e.register_rule(std::move(r));}}
}
```

## File: submodules/intentio/primitives/intention-emitter/src/intention_emitter.cpp
```cpp
#include "consilium/intentio/emitter/intention_emitter.hpp"
#include <algorithm>
#include <chrono>
#include <unordered_map>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
void merge_unique(std::vector<std::string>& dst,const std::vector<std::string>& src){for(const auto&s:src)if(std::find(dst.begin(),dst.end(),s)==dst.end())dst.push_back(s);}
void add_dep(std::vector<std::string>& d,const std::string& id){if(!id.empty()&&std::find(d.begin(),d.end(),id)==d.end())d.push_back(id);}
void add_assoc(std::vector<IntentionAssociation>& a,const std::string&id,AssociationRelation r,float w){if(id.empty())return;for(const auto&x:a)if(x.target_emitted_id==id&&x.relation==r)return;a.push_back({id,r,w});}
ActivationMap activation_map(const std::vector<IntentMatch>& a,const std::vector<IntentMatch>& b={}){ActivationMap m;for(const auto&x:a)m[x.key]={x.accepted,x.score};for(const auto&x:b)m[x.key]={x.accepted,x.score};return m;}
}
IntentionEmitter::IntentionEmitter():aliases_(std::make_shared<VariableAliasRegistry>()){}
IntentionEmitter::IntentionEmitter(EmitterConfig c):config_(std::move(c)),aliases_(std::make_shared<VariableAliasRegistry>()){}
void IntentionEmitter::set_aliases(VariableAliasRegistry::Ptr p){aliases_=p?std::move(p):std::make_shared<VariableAliasRegistry>();}
void IntentionEmitter::register_alias(std::string n,std::string v,bool e,std::string d){aliases_->register_alias(std::move(n),std::move(v),e,std::move(d));}
void IntentionEmitter::register_state_alias(std::string n,std::string k,std::string d,std::string desc){aliases_->register_state_alias(std::move(n),std::move(k),std::move(d),std::move(desc));}
void IntentionEmitter::register_dynamic_alias(std::string n,VariableAliasRegistry::DynamicProvider p,std::string d,std::string desc){aliases_->register_dynamic_alias(std::move(n),std::move(p),std::move(d),std::move(desc));}
void IntentionEmitter::register_rule(IntentionRule r){if(r.name.empty())return;auto i=std::find_if(rules_.begin(),rules_.end(),[&](const auto&x){return x.name==r.name;});if(i==rules_.end())rules_.push_back(std::move(r));else *i=std::move(r);sort_rules();}
void IntentionEmitter::unregister_rule(const std::string& n){rules_.erase(std::remove_if(rules_.begin(),rules_.end(),[&](const auto&r){return r.name==n;}),rules_.end());}
void IntentionEmitter::clear_rules(){rules_.clear();}
bool IntentionEmitter::has_rule(const std::string& n)const{return std::any_of(rules_.begin(),rules_.end(),[&](const auto&r){return r.name==n;});}
void IntentionEmitter::sort_rules(){std::stable_sort(rules_.begin(),rules_.end(),[](const auto&a,const auto&b){return a.priority>b.priority;});}
EmitPolicyHint IntentionEmitter::effective_policy(const IntentionRule&r)const{switch(r.policy_mode){case RulePolicyMode::Inherit:return config_.default_action_policy;case RulePolicyMode::Auto:return EmitPolicyHint::Auto;case RulePolicyMode::RequireConfirmation:return EmitPolicyHint::RequireConfirmation;case RulePolicyMode::Deny:return EmitPolicyHint::Deny;}return config_.default_action_policy;}
bool IntentionEmitter::rule_matches(const IntentionRule&r,const SystemState&s,const ActivationMap&a)const{return (r.trigger.empty()||evaluate_trigger(r.trigger,s,a))&&(!r.condition||r.condition(s,a));}
std::string IntentionEmitter::resolve_template(const std::string&t,const SystemState&s)const{return !config_.expand_aliases||!aliases_?t:aliases_->resolve(t,s,config_.max_alias_depth);}
std::string IntentionEmitter::resolve_text(const std::string&t,const SystemState&s,std::vector<std::string>&resolved)const{if(t.empty()||!config_.expand_aliases||!aliases_)return t;auto r=aliases_->resolve_detailed(t,s,config_.max_alias_depth);merge_unique(resolved,r.resolved_aliases);return r.text;}
EmittedIntention IntentionEmitter::build_emitted(const IntentionRule&r,size_t seq,int clause,const std::string&default_key,float confidence,const std::string&fallback,const SystemState&s,const ActivationMap&a,std::vector<std::string>&resolved)const{
 EmittedIntention o;o.emitted_id="emit-"+std::to_string(seq);o.rule_name=r.name;o.kind=r.kind;o.source_clause=clause;o.sequence_order=seq;o.priority=r.priority;o.urgency=r.urgency;o.importance=r.importance;o.social_expectation=r.social_expectation;
 o.intent_key=r.intent_key.empty()?default_key:resolve_text(r.intent_key,s,resolved);o.confidence=confidence;if(!o.intent_key.empty()){auto i=a.find(o.intent_key);if(i!=a.end()&&i->second.accepted)o.confidence=i->second.score;}
 o.title=resolve_text(r.title_template,s,resolved);o.cue_text=r.cue_text_template.empty()?fallback:resolve_text(r.cue_text_template,s,resolved);o.topic_id=resolve_text(r.topic_id_template,s,resolved);o.role=resolve_text(r.role_template,s,resolved);o.directive=resolve_text(r.directive_template,s,resolved);o.target_ref=resolve_text(r.target_ref_template,s,resolved);o.target=resolve_text(r.target_template,s,resolved);o.policy_hint=effective_policy(r);
 for(const auto&x:r.arg_templates) o.args.push_back(resolve_text(x,s,resolved));
 for(const auto&x:r.named_arg_templates) o.named_args[x.first]=resolve_text(x.second,s,resolved);
 for(const auto&x:r.param_templates) o.params[x.first]=resolve_text(x.second,s,resolved);
 o.metadata=r.metadata;
 if(r.customizer) r.customizer(s,a,o);
 return o;
}
EmissionBatch IntentionEmitter::emit(const SystemState&s,const ActivationMap&a)const{IntentResult i;i.state=s;for(const auto&x:a){IntentMatch m;m.key=x.first;m.accepted=x.second.accepted;m.score=x.second.score;i.matches.push_back(std::move(m));}return emit(i);}
EmissionBatch IntentionEmitter::emit(const IntentResult&ir)const{
 const auto start=std::chrono::steady_clock::now();EmissionBatch b;b.enabled=config_.enabled;b.state=ir.state;if(!config_.enabled)return b;
 auto global=activation_map(ir.matches,ir.state_matches);std::vector<const ClauseIntentResult*> units;for(const auto&u:ir.clause_results)units.push_back(&u);std::stable_sort(units.begin(),units.end(),[](auto*a,auto*c){return a->order!=c->order?a->order<c->order:a->clause_index<c->clause_index;});
 std::unordered_map<size_t,std::vector<std::string>> by_clause;std::unordered_map<std::string,std::vector<std::string>> by_rule;std::vector<const IntentionRule*> rule_refs;std::vector<std::string> previous;
 auto limit=[&](){return config_.max_emissions_per_run>0&&static_cast<int>(b.intentions.size())>=config_.max_emissions_per_run;};
 if(!units.empty())for(const auto*u:units){if(limit())break;auto act=activation_map(u->matches,u->state_matches);std::string cue=u->clean_text.empty()?u->raw_text:u->clean_text;std::vector<std::string> current;int count=0;
  for(const auto&r:rules_){if(limit()||(config_.max_emissions_per_clause>0&&count>=config_.max_emissions_per_clause))break;if(r.scope==EmitScope::Global||!rule_matches(r,u->state,act))continue;
   auto item=build_emitted(r,b.intentions.size(),static_cast<int>(u->clause_index),u->primary_intent,u->confidence,cue,u->state,act,b.resolved_aliases);
   if(config_.link_clause_sequence&&r.link_previous_in_sequence&&!previous.empty()){add_assoc(item.associations,previous.back(),AssociationRelation::Sequence,1.f);if(r.depends_on_previous_clause)for(const auto&id:previous)add_dep(item.depends_on,id);}
   if(config_.link_clause_attention&&r.link_attention)for(const auto&att:u->attentions){auto it=by_clause.find(att.source_clause);if(it!=by_clause.end())for(const auto&id:it->second)add_assoc(item.associations,id,AssociationRelation::Attention,att.weight);}
   current.push_back(item.emitted_id);by_clause[u->clause_index].push_back(item.emitted_id);by_rule[r.name].push_back(item.emitted_id);if(std::find(b.applied_rules.begin(),b.applied_rules.end(),r.name)==b.applied_rules.end())b.applied_rules.push_back(r.name);b.intentions.push_back(std::move(item));rule_refs.push_back(&r);++count;
  }if(!current.empty())previous=std::move(current);
 }
 for(const auto&r:rules_){if(limit())break;if(r.scope!=EmitScope::Global&&!(r.scope==EmitScope::PreferPerClause&&units.empty()))continue;if(!rule_matches(r,ir.state,global))continue;auto item=build_emitted(r,b.intentions.size(),-1,ir.primary_intent,ir.confidence,"",ir.state,global,b.resolved_aliases);if(config_.link_clause_sequence&&r.link_previous_in_sequence&&!previous.empty()){add_assoc(item.associations,previous.back(),AssociationRelation::Sequence,1.f);if(r.depends_on_previous_clause)for(const auto&id:previous)add_dep(item.depends_on,id);}by_rule[r.name].push_back(item.emitted_id);if(std::find(b.applied_rules.begin(),b.applied_rules.end(),r.name)==b.applied_rules.end())b.applied_rules.push_back(r.name);b.intentions.push_back(std::move(item));rule_refs.push_back(&r);}
 for(size_t i=0;i<b.intentions.size();++i)for(const auto&dep:rule_refs[i]->depends_on_rules){auto it=by_rule.find(dep);if(it!=by_rule.end())for(const auto&id:it->second)if(id!=b.intentions[i].emitted_id){add_dep(b.intentions[i].depends_on,id);add_assoc(b.intentions[i].associations,id,AssociationRelation::Explicit,1.f);}}
 if(config_.write_diagnostics_to_state){b.state.set("emit.count",static_cast<int>(b.intentions.size()));for(const auto&n:b.applied_rules)b.state.set("emit.rule."+n+".emitted",true);}b.elapsed_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();return b;
}
}
```

## File: submodules/intentio/primitives/intention-emitter/src/variable_alias.cpp
```cpp
#include "consilium/intentio/emitter/variable_alias.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::consilium::intentio {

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

} // namespace simulacrum::consilium::intentio
```

## File: submodules/intentio/primitives/intention-emitter/tests/test_intention_emitter.cpp
```cpp
#include "consilium/intentio/emitter/emit_config.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace simulacrum::consilium::intentio;
namespace {void check(bool v,const std::string&m){if(!v)throw std::runtime_error(m);}bool assoc(const EmittedIntention&i,const std::string&id,AssociationRelation r){for(const auto&a:i.associations)if(a.target_emitted_id==id&&a.relation==r)return true;return false;}}
int main(){try{
 VariableAliasRegistry aliases;aliases.register_alias("outer","Hi {who}");aliases.register_dynamic_alias("who",[](const SystemState&){return std::string("there");});auto rr=aliases.resolve_detailed(R"({{"x":"{outer}"}})",{});check(rr.text==R"({"x":"Hi there"})","alias nested/escape");aliases.register_alias("a","{b}");aliases.register_alias("b","{a}");check(aliases.resolve_detailed("{a}",{}).cycle_detected,"alias cycle");VariableAliasRegistry loaded;loaded.load_from_json_string(R"({"aliases":{"multi":["one","two"],"tone":{"state_key":"tone","default":"warm"}}})");check(loaded.resolve("{multi}:{tone}",{})=="one\ntwo:warm","json alias loader");
 IntentionEmitter e;IntentionRule r1;r1.name="action";r1.kind=EmittedKind::ActionRequest;r1.target_template="read";r1.arg_templates={"{state.file|main.cpp}"};r1.trigger.conditions={{"x",StateOp::Active,"",ConditionSource::Intent,.5f}};e.register_rule(r1);IntentionRule r2;r2.name="goal";r2.kind=EmittedKind::Goal;r2.depends_on_rules={"action"};r2.trigger.conditions=r1.trigger.conditions;e.register_rule(r2);IntentResult ir;IntentMatch gm;gm.key="x";gm.score=.8f;gm.raw_score=.8f;gm.base_score=.8f;gm.threshold=.5f;gm.accepted=true;ir.matches.push_back(gm);ir.state.set("file","source.cpp");auto b=e.emit(ir);check(b.intentions.size()==2,"global emit size");check(b.intentions[0].target=="read"&&b.intentions[0].args[0]=="source.cpp","structured proposal");check(b.intentions[1].depends_on.size()==1&&assoc(b.intentions[1],"emit-0",AssociationRelation::Explicit),"explicit dependency");
 IntentionEmitter pe;IntentionRule unit;unit.name="per";unit.scope=EmitScope::PerClause;unit.kind=EmittedKind::Reply;unit.trigger.conditions={{"x",StateOp::Active,"",ConditionSource::Intent,.5f}};unit.depends_on_previous_clause=true;pe.register_rule(unit);ClauseIntentResult c0;c0.order=0;c0.clause_index=10;IntentMatch cm;cm.key="x";cm.score=.9f;cm.accepted=true;c0.matches.push_back(cm);ClauseIntentResult c1;c1.order=1;c1.clause_index=20;c1.matches=c0.matches;c1.attentions.push_back({10,.8f,.9f});IntentResult cr;cr.clause_results={c1,c0};auto pb=pe.emit(cr);check(pb.intentions.size()==2&&pb.intentions[0].source_clause==10,"clause ordering");check(pb.intentions[1].depends_on==std::vector<std::string>{"emit-0"}&&assoc(pb.intentions[1],"emit-0",AssociationRelation::Sequence),"sequence and dependency");check(assoc(pb.intentions[1],"emit-0",AssociationRelation::Attention),"attention link");
 auto parsed=parse_emit_config_from_document(R"({"version":5,"phase_5_emit":{"default_action_policy":"confirm","aliases":{"f":{"state_key":"file","default":"x"}},"rules":[{"name":"read","kind":"action_request","target":"read","args":["{f}"],"conditions":[{"source":"intent","key":"x","op":"active"}]},{"name":"follow","kind":"goal","depends_on_rules":["read"]}]}})");check(parsed.configured&&parsed.rules.size()==2,"v5 emit config");IntentionEmitter configured;configure_emitter_from_config(configured,parsed);IntentResult ci;IntentMatch mm;mm.key="x";mm.score=.8f;mm.accepted=true;ci.matches.push_back(mm);ci.state.set("file","real.cpp");auto cb=configured.emit(ci);check(cb.intentions.size()==2&&cb.intentions[0].args[0]=="real.cpp","config applied");bool rejected=false;try{parse_emit_phase_json(R"({"rules":[{"name":"bad","kind":"action_request"}]})");}catch(...){rejected=true;}check(rejected,"invalid action request rejected");
 std::cout<<"[PASS] consilium_intention_emitter_tests\n";
 }catch(const std::exception&x){std::cerr<<"FAIL: "<<x.what()<<'\n';return 1;}return 0;}
```

## File: submodules/intentio/primitives/intention-emitter/CMakeLists.txt
```
add_library(consilium-intention-emitter STATIC
    src/variable_alias.cpp src/intention_emitter.cpp src/emit_config.cpp
    include/consilium/intentio/emitter/variable_alias.hpp
    include/consilium/intentio/emitter/intention_emitter.hpp
    include/consilium/intentio/emitter/emit_config.hpp)
add_library(Simulacrum::Consilium::Intentio::Emitter ALIAS consilium-intention-emitter)
target_include_directories(consilium-intention-emitter PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-intention-emitter
    PUBLIC Simulacrum::Consilium::Intentio::Types
    PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(consilium-intention-emitter PUBLIC cxx_std_17)
set_target_properties(consilium-intention-emitter PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-intention-emitter PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_intention_emitter_tests tests/test_intention_emitter.cpp)
    target_link_libraries(consilium_intention_emitter_tests PRIVATE Simulacrum::Consilium::Intentio::Emitter)
    target_compile_features(consilium_intention_emitter_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intention_emitter_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_intention_emitter_tests COMMAND consilium_intention_emitter_tests)
endif()
```

## File: submodules/intentio/CMakeLists.txt
```
cmake_minimum_required(VERSION 3.16)

option(CONSILIUM_INTENTIO_ENABLE_RECOGNIZER "Aktifkan intent-recognizer" ON)
option(CONSILIUM_INTENTIO_ENABLE_EMITTER "Aktifkan intention-emitter" ON)
option(CONSILIUM_INTENTIO_ENABLE_PIPELINE "Aktifkan intent-pipeline" ON)

add_subdirectory(primitives/intentio-types)

set(_has_recognizer OFF)
if(CONSILIUM_INTENTIO_ENABLE_RECOGNIZER AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/primitives/intent-recognizer/CMakeLists.txt")
    add_subdirectory(primitives/intent-recognizer)
    set(_has_recognizer ON)
endif()
set(_has_emitter OFF)
if(CONSILIUM_INTENTIO_ENABLE_EMITTER AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/primitives/intention-emitter/CMakeLists.txt")
    add_subdirectory(primitives/intention-emitter)
    set(_has_emitter ON)
endif()
set(_has_pipeline OFF)
if(CONSILIUM_INTENTIO_ENABLE_PIPELINE AND _has_recognizer AND _has_emitter AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/orchestration/intent-pipeline/CMakeLists.txt")
    add_subdirectory(orchestration/intent-pipeline)
    set(_has_pipeline ON)
endif()

add_library(consilium-intentio INTERFACE)
add_library(Simulacrum::Consilium::Intentio ALIAS consilium-intentio)
target_compile_features(consilium-intentio INTERFACE cxx_std_17)
target_link_libraries(consilium-intentio INTERFACE Simulacrum::Consilium::Intentio::Types)
foreach(_component IN ITEMS recognizer emitter pipeline)
    if(_has_${_component})
        if(_component STREQUAL "recognizer")
            target_link_libraries(consilium-intentio INTERFACE Simulacrum::Consilium::Intentio::Recognizer)
        elseif(_component STREQUAL "emitter")
            target_link_libraries(consilium-intentio INTERFACE Simulacrum::Consilium::Intentio::Emitter)
        else()
            target_link_libraries(consilium-intentio INTERFACE Simulacrum::Consilium::Intentio::Pipeline)
        endif()
        string(TOUPPER "${_component}" _component_upper)
        target_compile_definitions(consilium-intentio INTERFACE CONSILIUM_INTENTIO_HAS_${_component_upper}=1)
    else()
        string(TOUPPER "${_component}" _component_upper)
        target_compile_definitions(consilium-intentio INTERFACE CONSILIUM_INTENTIO_HAS_${_component_upper}=0)
    endif()
endforeach()
```

## File: submodules/orchestration/consilium-coordinator/include/consilium/coordinator/consilium_coordinator.hpp
```cpp
#pragma once
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include "consilium/voluntas/voluntas_engine.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace simulacrum::consilium {
struct TurnInput { std::string session_id="default",correlation_id; int64_t now_ms=0; intentio::IntentQuery query; };
struct DispatchedIntention { std::string emitted_id; voluntas::IntentionId voluntas_id=0; intentio::EmittedKind emitted_kind=intentio::EmittedKind::Goal; size_t sequence_order=0; std::vector<voluntas::IntentionId> depends_on; };
struct DeniedEmission { std::string emitted_id,rule_name; intentio::EmittedKind kind=intentio::EmittedKind::ActionRequest; std::string reason; };
struct TurnOutcome { intentio::PipelineResult intentio_result; std::vector<DispatchedIntention> dispatched_intentions; std::vector<voluntas::DirectiveResult> directive_results; std::vector<DeniedEmission> denied_emissions; voluntas::ReplyEvaluation reply_evaluation; voluntas::AgendaSnapshot voluntas_snapshot; };
class ConsiliumCoordinator {
public:
 ConsiliumCoordinator(std::shared_ptr<intentio::IntentPipeline>,std::shared_ptr<voluntas::IVoluntasEngine> = nullptr);
 static void project_voluntas_state(const voluntas::AgendaSnapshot&,intentio::SystemState&);
 TurnOutcome process_turn(const TurnInput&);
 intentio::IntentPipeline& pipeline(){return *pipeline_;} voluntas::IVoluntasEngine& voluntas(){return *voluntas_;}
 const intentio::IntentPipeline& pipeline()const{return *pipeline_;} const voluntas::IVoluntasEngine& voluntas()const{return *voluntas_;}
private: std::shared_ptr<intentio::IntentPipeline> pipeline_; std::shared_ptr<voluntas::IVoluntasEngine> voluntas_;
};
}
```

## File: submodules/orchestration/consilium-coordinator/src/consilium_coordinator.cpp
```cpp
#include "consilium/coordinator/consilium_coordinator.hpp"
#include <algorithm>
#include <charconv>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
namespace simulacrum::consilium {
namespace {
int64_t parse_positive_int64(const std::string& text) noexcept {if(text.empty())return 0;int64_t value=0;const auto res=std::from_chars(text.data(),text.data()+text.size(),value);return res.ec==std::errc{}&&res.ptr==text.data()+text.size()&&value>0?value:0;}
voluntas::WorkDirective parse_work_directive(const std::string& text) noexcept {if(text=="pause")return voluntas::WorkDirective::Pause;if(text=="resume")return voluntas::WorkDirective::Resume;if(text=="revise")return voluntas::WorkDirective::Revise;if(text=="cancel")return voluntas::WorkDirective::Cancel;return voluntas::WorkDirective::None;}
voluntas::IntentionKind map_intention_kind(intentio::EmittedKind kind) noexcept {switch(kind){case intentio::EmittedKind::Reply:return voluntas::IntentionKind::ReplyUser;case intentio::EmittedKind::Maintenance:return voluntas::IntentionKind::MaintainMemory;case intentio::EmittedKind::Goal:case intentio::EmittedKind::Directive:case intentio::EmittedKind::ActionRequest:case intentio::EmittedKind::Custom:return voluntas::IntentionKind::AdvanceGoal;}return voluntas::IntentionKind::AdvanceGoal;}
}
ConsiliumCoordinator::ConsiliumCoordinator(std::shared_ptr<intentio::IntentPipeline> pipeline,std::shared_ptr<voluntas::IVoluntasEngine> voluntas):pipeline_(std::move(pipeline)),voluntas_(voluntas?std::move(voluntas):std::make_shared<voluntas::VoluntasSkeleton>()){if(!pipeline_)throw std::invalid_argument("IntentPipeline tidak boleh null");}
void ConsiliumCoordinator::project_voluntas_state(const voluntas::AgendaSnapshot& snap,intentio::SystemState& state){auto set_if_absent=[&](const std::string&key,auto value){if(!state.has(key))state.set(key,value);};set_if_absent("voluntas.has_active_goal",snap.has_active_goal);set_if_absent("voluntas.active_goal_id",std::to_string(snap.active_goal_id));set_if_absent("voluntas.active_goal_title",snap.active_goal_title);set_if_absent("voluntas.reply_deferred",snap.reply_deferred);set_if_absent("voluntas.forced_by_timeout",snap.forced_by_timeout);set_if_absent("voluntas.active_intentions_count",static_cast<int>(snap.active_intentions_count));set_if_absent("voluntas.deferred_intentions_count",static_cast<int>(snap.deferred_intentions_count));set_if_absent("voluntas.next_wake_ms",std::to_string(snap.next_wake_ms));}
TurnOutcome ConsiliumCoordinator::process_turn(const TurnInput& input){
 TurnOutcome outcome;intentio::IntentQuery query=input.query;const auto before=voluntas_->snapshot(input.now_ms);project_voluntas_state(before,query.state);outcome.intentio_result=pipeline_->process(query);
 const auto& items=outcome.intentio_result.emission.intentions;const size_t n=items.size();std::vector<size_t> order(n);std::iota(order.begin(),order.end(),0);std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){return items[a].sequence_order<items[b].sequence_order;});
 std::unordered_map<std::string,size_t> emitted_index;emitted_index.reserve(n);for(size_t i=0;i<n;++i)if(!items[i].emitted_id.empty())emitted_index[items[i].emitted_id]=i;
 std::vector<bool> processed(n,false);std::unordered_map<std::string,voluntas::IntentionId> id_map;std::unordered_set<std::string> denied_ids;float max_social=0.0f;bool saw_reply=false;
 for(size_t step=0;step<n;++step){size_t chosen=n;for(size_t idx:order){if(processed[idx])continue;bool ready=true;for(const auto&dep:items[idx].depends_on){auto found=emitted_index.find(dep);if(found!=emitted_index.end()&&found->second!=idx&&!processed[found->second]){ready=false;break;}}if(ready){chosen=idx;break;}}if(chosen==n){for(size_t idx:order)if(!processed[idx]){chosen=idx;break;}}if(chosen==n)break;processed[chosen]=true;const auto&item=items[chosen];
  if(item.policy_hint==intentio::EmitPolicyHint::Deny){if(!item.emitted_id.empty())denied_ids.insert(item.emitted_id);outcome.denied_emissions.push_back({item.emitted_id,item.rule_name,item.kind,"blocked by EmitPolicyHint::Deny"});continue;}
  bool prereq_denied=false;for(const auto&dep:item.depends_on)if(denied_ids.count(dep)){prereq_denied=true;break;}if(prereq_denied){if(!item.emitted_id.empty())denied_ids.insert(item.emitted_id);outcome.denied_emissions.push_back({item.emitted_id,item.rule_name,item.kind,"prerequisite_denied"});continue;}
  if(item.kind==intentio::EmittedKind::Directive){voluntas::DirectiveRequest d;d.directive=parse_work_directive(item.directive);d.target_goal_id=parse_positive_int64(item.target_ref);d.session_id=input.session_id;d.note=!item.cue_text.empty()?item.cue_text:item.title;d.now_ms=input.now_ms;outcome.directive_results.push_back(voluntas_->apply_directive(d));continue;}
  if(item.kind==intentio::EmittedKind::Reply){if(!saw_reply||item.social_expectation>max_social){max_social=item.social_expectation;saw_reply=true;}}
  voluntas::AgendaItem agenda;agenda.kind=map_intention_kind(item.kind);agenda.status=voluntas::IntentionStatus::Pending;agenda.session_id=input.session_id;agenda.topic_id=item.topic_id;agenda.cue_text=!item.title.empty()?item.title:item.cue_text;agenda.batch_correlation_id=input.correlation_id;agenda.external_emitted_id=item.emitted_id;agenda.sequence_order=item.sequence_order;agenda.urgency=item.urgency;agenda.importance=item.importance;agenda.social_expectation=item.social_expectation;agenda.created_at_ms=input.now_ms;agenda.updated_at_ms=input.now_ms;agenda.linked_goal_id=parse_positive_int64(item.target_ref);if(agenda.linked_goal_id==0){auto goal=item.params.find("goal_id");if(goal!=item.params.end())agenda.linked_goal_id=parse_positive_int64(goal->second);}for(const auto&dep:item.depends_on){auto found=id_map.find(dep);if(found!=id_map.end())agenda.depends_on.push_back(found->second);}
  const auto assigned=voluntas_->register_intention(std::move(agenda));if(!item.emitted_id.empty())id_map[item.emitted_id]=assigned;DispatchedIntention dispatched;dispatched.emitted_id=item.emitted_id;dispatched.voluntas_id=assigned;dispatched.emitted_kind=item.kind;dispatched.sequence_order=item.sequence_order;for(const auto&dep:item.depends_on){auto found=id_map.find(dep);if(found!=id_map.end())dispatched.depends_on.push_back(found->second);}outcome.dispatched_intentions.push_back(std::move(dispatched));
 }
 const float eval_social=saw_reply?max_social:0.0f;outcome.reply_evaluation=voluntas_->evaluate_reply(input.session_id,eval_social,input.now_ms);outcome.voluntas_snapshot=voluntas_->snapshot(input.now_ms);return outcome;
}
}
```

## File: submodules/orchestration/consilium-coordinator/CMakeLists.txt
```
add_library(consilium-coordinator STATIC src/consilium_coordinator.cpp include/consilium/coordinator/consilium_coordinator.hpp)
add_library(Simulacrum::Consilium::Coordinator ALIAS consilium-coordinator)
target_include_directories(consilium-coordinator PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-coordinator PUBLIC Simulacrum::Consilium::Intentio Simulacrum::Consilium::Voluntas)
target_compile_features(consilium-coordinator PUBLIC cxx_std_17)
set_target_properties(consilium-coordinator PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-coordinator PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
```

## File: submodules/orchestration/machina-adapter/include/consilium/runtime/machina_embedding_adapter.hpp
```cpp
#pragma once

#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include "machina/machina.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::consilium::runtime {

class MachinaEmbeddingAdapter final : public intentio::EmbeddingAdapter {
public:
    MachinaEmbeddingAdapter();
    ~MachinaEmbeddingAdapter() override;
    MachinaEmbeddingAdapter(const MachinaEmbeddingAdapter&) = delete;
    MachinaEmbeddingAdapter& operator=(const MachinaEmbeddingAdapter&) = delete;

    bool initialize(const std::string& config_or_model_path) override;
    bool initialize(const machina::ModelConfig& model_cfg,
                    const machina::MachinaConfig& env_cfg = {});
    bool initialize_shared(std::shared_ptr<machina::Machina> shared_machina,
                           const machina::ModelConfig& model_cfg);
    void shutdown();

    bool ready() const override;
    int dimension() const override;
    std::string identity_fingerprint() const override;
    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::consilium::runtime
```

## File: submodules/orchestration/machina-adapter/src/machina_embedding_adapter.cpp
```cpp
#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <utility>

namespace simulacrum::consilium::runtime {
namespace {

bool ends_with_ci(const std::string& value, const std::string& suffix) {
    if (value.size() < suffix.size()) return false;
    const size_t offset = value.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(value[offset + i]);
        unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

machina::ModelConfig default_model_config(const std::string& path) {
    machina::ModelConfig config;
    config.modality = machina::Modality::Embedding;
    config.backend = "llama_cpp";
    config.path = path;
    config.context_length = 2048;
    machina::EmbeddingParams embedding;
    embedding.pooling = "auto";
    embedding.normalize = true;
    embedding.batch_size = 16;
    config.embedding = embedding;
    config.backend_options("llama_cpp")["n_batch"] = int64_t{512};
    config.backend_options("llama_cpp")["n_ubatch"] = int64_t{512};
    return config;
}

machina::MachinaConfig default_env_config(const machina::ModelConfig& model) {
    machina::MachinaConfig config;
    config.default_backends.embedding =
        model.backend.empty() || model.backend == "auto" ? "llama_cpp" : model.backend;
    config.batch_pool.enabled = true;
    config.batch_pool.embedding_batch_size = static_cast<uint32_t>(
        std::max<int32_t>(1, model.embedding_params().batch_size));
    config.batch_pool.embedding_cache_size = 256;
    return config;
}

machina::GenerateRequest embed_request(const std::string& text) {
    machina::GenerateRequest request;
    request.input = machina::TextInput{text, {}, {}};
    request.options.max_tokens = 0;
    return request;
}

} // namespace

struct MachinaEmbeddingAdapter::Impl {
    mutable std::shared_mutex mutex;
    std::mutex init_mutex;
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig model_config;
    int embedding_dimension = 0;
    std::string fingerprint;
    bool is_ready = false;
    bool owns_runtime = false;

    void reset_locked() {
        if (owns_runtime && runtime) runtime->shutdown();
        runtime.reset();
        model_config = {};
        embedding_dimension = 0;
        fingerprint.clear();
        is_ready = false;
        owns_runtime = false;
    }

    bool probe_and_commit(std::shared_ptr<machina::Machina> candidate,
                          machina::ModelConfig config, bool owns) {
        if (!candidate) return false;
        if (config.modality == machina::Modality::Auto)
            config.modality = machina::Modality::Embedding;
        if (config.modality != machina::Modality::Embedding || config.path.empty()) return false;
        const auto result = candidate->generate(
            machina::ConfigSource<machina::ModelConfig>(config), embed_request("probe"));
        const auto* embedding = result.ok() ? result.value.as_embedding() : nullptr;
        if (!embedding || embedding->values.empty() || embedding->dimension <= 0) return false;
        std::string identity = embedding->identity.to_string();
        if (identity.empty()) identity = config.path + "|dim=" + std::to_string(embedding->dimension);
        std::unique_lock<std::shared_mutex> lock(mutex);
        reset_locked();
        runtime = std::move(candidate);
        model_config = std::move(config);
        embedding_dimension = embedding->dimension;
        fingerprint = std::move(identity);
        is_ready = true;
        owns_runtime = owns;
        return true;
    }
};

MachinaEmbeddingAdapter::MachinaEmbeddingAdapter() : impl_(std::make_unique<Impl>()) {}
MachinaEmbeddingAdapter::~MachinaEmbeddingAdapter() { shutdown(); }

void MachinaEmbeddingAdapter::shutdown() {
    if (!impl_) return;
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    std::unique_lock<std::shared_mutex> lock(impl_->mutex);
    impl_->reset_locked();
}

bool MachinaEmbeddingAdapter::initialize(const std::string& source) {
    if (source.empty()) return false;
    std::error_code error;
    if (!std::filesystem::is_regular_file(source, error) || error) {
        std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
        std::unique_lock<std::shared_mutex> lock(impl_->mutex);
        impl_->reset_locked();
        return false;
    }
    try {
        auto config = ends_with_ci(source, ".json")
            ? machina::load_model_config(source) : default_model_config(source);
        return initialize(config, default_env_config(config));
    } catch (...) {
        std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
        std::unique_lock<std::shared_mutex> lock(impl_->mutex);
        impl_->reset_locked();
        return false;
    }
}

bool MachinaEmbeddingAdapter::initialize(const machina::ModelConfig& config,
                                         const machina::MachinaConfig& env) {
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    try {
        auto runtime = std::make_shared<machina::Machina>();
        runtime->configure(machina::ConfigSource<machina::MachinaConfig>(env));
        if (!impl_->probe_and_commit(runtime, config, true)) {
            runtime->shutdown();
            std::unique_lock<std::shared_mutex> lock(impl_->mutex);
            impl_->reset_locked();
            return false;
        }
        return true;
    } catch (...) {
        std::unique_lock<std::shared_mutex> lock(impl_->mutex);
        impl_->reset_locked();
        return false;
    }
}

bool MachinaEmbeddingAdapter::initialize_shared(std::shared_ptr<machina::Machina> runtime,
                                                const machina::ModelConfig& config) {
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    if (!impl_->probe_and_commit(std::move(runtime), config, false)) {
        std::unique_lock<std::shared_mutex> lock(impl_->mutex);
        impl_->reset_locked();
        return false;
    }
    return true;
}

bool MachinaEmbeddingAdapter::ready() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready;
}
int MachinaEmbeddingAdapter::dimension() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready ? impl_->embedding_dimension : 0;
}
std::string MachinaEmbeddingAdapter::identity_fingerprint() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready ? impl_->fingerprint : std::string{};
}

std::vector<float> MachinaEmbeddingAdapter::embed(const std::string& text) {
    if (text.empty()) return {};
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig config;
    {
        std::shared_lock<std::shared_mutex> lock(impl_->mutex);
        if (!impl_->is_ready || !impl_->runtime) return {};
        runtime = impl_->runtime;
        config = impl_->model_config;
    }
    const auto result = runtime->generate(
        machina::ConfigSource<machina::ModelConfig>(std::move(config)), embed_request(text));
    if (!result.ok()) return {};
    const auto* embedding = result.value.as_embedding();
    return embedding ? embedding->values : std::vector<float>{};
}

std::vector<std::vector<float>> MachinaEmbeddingAdapter::embed_batch(
        const std::vector<std::string>& texts) {
    if (texts.empty()) return {};
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig config;
    {
        std::shared_lock<std::shared_mutex> lock(impl_->mutex);
        if (!impl_->is_ready || !impl_->runtime) return {};
        runtime = impl_->runtime;
        config = impl_->model_config;
    }
    std::vector<machina::GenerateRequest> requests;
    std::vector<size_t> original_indices;
    requests.reserve(texts.size());
    original_indices.reserve(texts.size());
    for (size_t i = 0; i < texts.size(); ++i) {
        if (!texts[i].empty()) {
            requests.push_back(embed_request(texts[i]));
            original_indices.push_back(i);
        }
    }
    std::vector<std::vector<float>> output(texts.size());
    if (requests.empty()) return output;
    const auto batch = runtime->generate_batch(
        machina::ConfigSource<machina::ModelConfig>(std::move(config)), requests);
    if (!batch.ok()) return output;
    for (const auto& item : batch.value.items) {
        if (!item.ok() || item.input_index >= original_indices.size()) continue;
        const auto* embedding = item.result.as_embedding();
        if (embedding) output[original_indices[item.input_index]] = embedding->values;
    }
    return output;
}

} // namespace simulacrum::consilium::runtime
```

## File: submodules/orchestration/machina-adapter/CMakeLists.txt
```
add_library(consilium-machina-adapter STATIC
    src/machina_embedding_adapter.cpp
    include/consilium/runtime/machina_embedding_adapter.hpp
)
add_library(Simulacrum::Consilium::MachinaAdapter ALIAS consilium-machina-adapter)
target_include_directories(consilium-machina-adapter PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-machina-adapter PUBLIC
    Simulacrum::Consilium::Intentio::Recognizer
    Simulacrum::Machina)
target_compile_features(consilium-machina-adapter PUBLIC cxx_std_17)
set_target_properties(consilium-machina-adapter PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-machina-adapter PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
```

## File: submodules/voluntas/orchestration/voluntas-runtime/include/consilium/voluntas/voluntas_engine.hpp
```cpp
#pragma once

#include "consilium/voluntas/agenda_store.hpp"
#include "consilium/voluntas/voluntas_types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::consilium::voluntas {

class IVoluntasEngine {
public:
    using UrgencyHookFn = std::function<float(const AgendaItem&, const GoalRecord*, int64_t)>;
    virtual ~IVoluntasEngine() = default;
    virtual IntentionId register_intention(AgendaItem item) = 0;
    virtual bool update_status(IntentionId id, IntentionStatus status, int64_t now_ms = 0) = 0;
    virtual std::optional<AgendaItem> get_intention(IntentionId id) const = 0;
    virtual std::vector<AgendaItem> list_intentions(bool active_only = true) const = 0;
    virtual DirectiveResult apply_directive(const DirectiveRequest& req) = 0;
    virtual ReplyEvaluation evaluate_reply(const std::string& session_id,
                                           float social_expectation,
                                           int64_t now_ms) const = 0;
    virtual AgendaSnapshot snapshot(int64_t now_ms = 0) const = 0;
    virtual void clear() = 0;

    virtual GoalId create_goal(GoalRecord goal) { (void)goal; return 0; }
    virtual bool update_goal(const GoalRecord& goal) { (void)goal; return false; }
    virtual std::optional<GoalRecord> get_goal(GoalId id) const { (void)id; return std::nullopt; }
    virtual std::vector<GoalRecord> list_goals(bool open_only = true,
                                               GoalId parent_goal_id = -1) const {
        (void)open_only;
        (void)parent_goal_id;
        return {};
    }
    virtual SelectResult select_next(int64_t now_ms, const std::string& session_id = "") {
        (void)now_ms;
        (void)session_id;
        return {};
    }
    virtual size_t wake_knowledge_gap(const std::string& topic_id, int64_t now_ms = 0) {
        (void)topic_id;
        (void)now_ms;
        return 0;
    }
    virtual std::vector<WorkRevision> list_revisions(GoalId goal_id = 0) const {
        (void)goal_id;
        return {};
    }
    virtual PruneResult prune_closed(const PruneOptions& options = {}) {
        (void)options;
        return {};
    }
    virtual void set_urgency_profile_layer(const std::string& name, UrgencyProfile profile) {(void)name;(void)profile;}
    virtual bool remove_urgency_profile_layer(const std::string& name) {(void)name;return false;}
    virtual void clear_urgency_profile_layers() {}
    virtual UrgencyProfile effective_urgency_profile() const {return {};}
    virtual void set_urgency_hook(UrgencyHookFn hook) {(void)hook;}
};

class VoluntasEngine final : public IVoluntasEngine {
public:
    VoluntasEngine();
    explicit VoluntasEngine(std::shared_ptr<IAgendaStore> store);

    bool open_sqlite(const std::string& db_path, std::string* error_out = nullptr);
    bool attach_sqlite(SqliteHandleView handle, std::string* error_out = nullptr);
    IAgendaStore& store() noexcept { return *store_; }
    const IAgendaStore& store() const noexcept { return *store_; }

    IntentionId register_intention(AgendaItem item) override;
    bool update_status(IntentionId id, IntentionStatus status, int64_t now_ms = 0) override;
    std::optional<AgendaItem> get_intention(IntentionId id) const override;
    std::vector<AgendaItem> list_intentions(bool active_only = true) const override;
    DirectiveResult apply_directive(const DirectiveRequest& req) override;
    ReplyEvaluation evaluate_reply(const std::string& session_id, float social_expectation,
                                   int64_t now_ms) const override;
    AgendaSnapshot snapshot(int64_t now_ms = 0) const override;
    void clear() override;
    GoalId create_goal(GoalRecord goal) override;
    bool update_goal(const GoalRecord& goal) override;
    std::optional<GoalRecord> get_goal(GoalId id) const override;
    std::vector<GoalRecord> list_goals(bool open_only = true,
                                       GoalId parent_goal_id = -1) const override;
    SelectResult select_next(int64_t now_ms, const std::string& session_id = "") override;
    size_t wake_knowledge_gap(const std::string& topic_id, int64_t now_ms = 0) override;
    std::vector<WorkRevision> list_revisions(GoalId goal_id = 0) const override;
    PruneResult prune_closed(const PruneOptions& options = {}) override;
    void set_urgency_profile_layer(const std::string& name, UrgencyProfile profile) override;
    bool remove_urgency_profile_layer(const std::string& name) override;
    void clear_urgency_profile_layers() override;
    UrgencyProfile effective_urgency_profile() const override;
    void set_urgency_hook(UrgencyHookFn hook) override;

private:
    mutable std::mutex mutex_;
    std::shared_ptr<IAgendaStore> store_;
    std::map<std::string, UrgencyProfile> profile_layers_;
    UrgencyHookFn urgency_hook_;
    UrgencyProfile merge_profiles_locked() const;
    float compute_effective_urgency_locked(const AgendaItem&, const GoalRecord*, const UrgencyProfile&, int64_t) const;
    void rollup_waiting_parent_locked(GoalId, int64_t);
    std::vector<IntentionId> propagate_cancellations_locked(int64_t now_ms);
};

using VoluntasSkeleton = VoluntasEngine;

} // namespace simulacrum::consilium::voluntas
```

## File: submodules/voluntas/orchestration/voluntas-runtime/src/voluntas_engine.cpp
```cpp
#include "consilium/voluntas/voluntas_engine.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace simulacrum::consilium::voluntas {
namespace {
bool goal_tree_suppressed(GoalId id, const std::unordered_map<GoalId, GoalRecord>& goals) {
    std::unordered_set<GoalId> seen;
    while (id > 0 && seen.insert(id).second) {
        const auto it = goals.find(id);
        if (it == goals.end()) return false;
        if (it->second.paused || it->second.status == GoalStatus::Cancelled || it->second.status == GoalStatus::Blocked) return true;
        id = it->second.parent_goal_id;
    }
    return false;
}
bool goal_tree_cancelled(GoalId id, const std::unordered_map<GoalId, GoalRecord>& goals) {
    std::unordered_set<GoalId> seen;
    while (id > 0 && seen.insert(id).second) {
        const auto it = goals.find(id);
        if (it == goals.end()) return false;
        if (it->second.status == GoalStatus::Cancelled) return true;
        id = it->second.parent_goal_id;
    }
    return false;
}
bool direct_advance_blocked(GoalId id, const std::unordered_map<GoalId, GoalRecord>& goals) {
    const auto it = goals.find(id);
    if (id <= 0 || it == goals.end()) return false;
    const auto status = it->second.status;
    return status == GoalStatus::Blocked || status == GoalStatus::WaitingChildren || status == GoalStatus::Achieved || status == GoalStatus::Cancelled;
}
std::unordered_set<GoalId> collect_goal_tree(GoalId root, const std::vector<GoalRecord>& goals) {
    std::unordered_set<GoalId> result;
    if (root <= 0) return result;
    result.insert(root);
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& goal : goals) if (result.count(goal.parent_goal_id) && result.insert(goal.goal_id).second) changed = true;
    }
    return result;
}
}

VoluntasEngine::VoluntasEngine() : store_(std::make_shared<InMemoryAgendaStore>()) {}
VoluntasEngine::VoluntasEngine(std::shared_ptr<IAgendaStore> store) : store_(store ? std::move(store) : std::make_shared<InMemoryAgendaStore>()) {}
bool VoluntasEngine::open_sqlite(const std::string& path, std::string* error) {
    auto candidate = std::make_shared<SqliteAgendaStore>();
    if (!candidate->open(path, error)) return false;
    std::lock_guard<std::mutex> lock(mutex_); store_ = std::move(candidate); return true;
}
bool VoluntasEngine::attach_sqlite(SqliteHandleView handle, std::string* error) {
    auto candidate = std::make_shared<SqliteAgendaStore>();
    if (!candidate->attach(handle, error)) return false;
    std::lock_guard<std::mutex> lock(mutex_); store_ = std::move(candidate); return true;
}
void VoluntasEngine::set_urgency_profile_layer(const std::string& name, UrgencyProfile profile) {
    if (name.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_); profile_layers_[name] = std::move(profile);
}
bool VoluntasEngine::remove_urgency_profile_layer(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_); return profile_layers_.erase(name) != 0;
}
void VoluntasEngine::clear_urgency_profile_layers() { std::lock_guard<std::mutex> lock(mutex_); profile_layers_.clear(); }
UrgencyProfile VoluntasEngine::effective_urgency_profile() const { std::lock_guard<std::mutex> lock(mutex_); return merge_profiles_locked(); }
void VoluntasEngine::set_urgency_hook(UrgencyHookFn hook) { std::lock_guard<std::mutex> lock(mutex_); urgency_hook_ = std::move(hook); }
UrgencyProfile VoluntasEngine::merge_profiles_locked() const {
    UrgencyProfile result; result.weights.urgency_weight = 1.0f; result.weights.aging_cap = 0.5f; result.reply_policy = ReplyPolicyConfig{};
    for (const auto& entry : profile_layers_) {
        const auto& layer = entry.second;
        if (layer.mode != ProfileLayerMode::Override) continue;
        const float w = std::isfinite(layer.weight) ? layer.weight : 1.0f;
        if (layer.weights.urgency_weight) result.weights.urgency_weight = w * *layer.weights.urgency_weight;
        result.weights.importance_weight = w * layer.weights.importance_weight;
        result.weights.social_weight = w * layer.weights.social_weight;
        result.weights.aging_rate_per_hour = w * layer.weights.aging_rate_per_hour;
        if (layer.weights.aging_cap) result.weights.aging_cap = std::max(0.0f, w * *layer.weights.aging_cap);
        result.weights.persistent_goal_bias = w * layer.weights.persistent_goal_bias;
        for (const auto& v : layer.kind_bias) result.kind_bias[v.first] = w * v.second;
        for (const auto& v : layer.topic_bias) result.topic_bias[v.first] = w * v.second;
        result.noise.amplitude = std::max(0.0f, w * layer.noise.amplitude);
        result.noise.seed = layer.noise.seed;
        if (layer.noise.window_ms > 0) result.noise.window_ms = layer.noise.window_ms;
        if (layer.reply_policy) result.reply_policy = layer.reply_policy;
    }
    for (const auto& entry : profile_layers_) {
        const auto& layer = entry.second;
        if (layer.mode != ProfileLayerMode::Additive) continue;
        const float w = std::isfinite(layer.weight) ? layer.weight : 1.0f;
        if (layer.weights.urgency_weight) result.weights.urgency_weight = result.weights.urgency_weight.value_or(1.0f) + w * *layer.weights.urgency_weight;
        result.weights.importance_weight += w * layer.weights.importance_weight;
        result.weights.social_weight += w * layer.weights.social_weight;
        result.weights.aging_rate_per_hour += w * layer.weights.aging_rate_per_hour;
        if (layer.weights.aging_cap) result.weights.aging_cap = std::max(0.0f, result.weights.aging_cap.value_or(0.5f) + w * *layer.weights.aging_cap);
        result.weights.persistent_goal_bias += w * layer.weights.persistent_goal_bias;
        for (const auto& v : layer.kind_bias) result.kind_bias[v.first] += w * v.second;
        for (const auto& v : layer.topic_bias) result.topic_bias[v.first] += w * v.second;
        result.noise.amplitude = std::max(0.0f, result.noise.amplitude + w * layer.noise.amplitude);
        if (layer.noise.seed) result.noise.seed ^= layer.noise.seed;
        if (layer.noise.window_ms > 0) result.noise.window_ms = layer.noise.window_ms;
        if (layer.reply_policy) {
            auto& p = *result.reply_policy;
            p.reply_now_threshold += w * layer.reply_policy->reply_now_threshold;
            p.defer_threshold += w * layer.reply_policy->defer_threshold;
            p.active_goal_suppression += w * layer.reply_policy->active_goal_suppression;
            if (layer.reply_policy->default_defer_ms > 0) p.default_defer_ms = layer.reply_policy->default_defer_ms;
            if (layer.reply_policy->max_defer_ms > 0) p.max_defer_ms = layer.reply_policy->max_defer_ms;
        }
    }
    return result;
}
float VoluntasEngine::compute_effective_urgency_locked(const AgendaItem& item, const GoalRecord* goal, const UrgencyProfile& profile, int64_t now) const {
    float score = profile.weights.urgency_weight.value_or(1.0f) * item.urgency + profile.weights.importance_weight * (goal ? std::max(item.importance, goal->importance) : item.importance);
    if (item.kind == IntentionKind::ReplyUser) score += profile.weights.social_weight * item.social_expectation;
    if (item.horizon == GoalHorizon::Persistent || (goal && goal->horizon == GoalHorizon::Persistent)) score += profile.weights.persistent_goal_bias;
    const auto kind = profile.kind_bias.find(item.kind); if (kind != profile.kind_bias.end()) score += kind->second;
    const auto& topic = !item.topic_id.empty() ? item.topic_id : (goal ? goal->topic_id : item.topic_id);
    const auto topic_bias = profile.topic_bias.find(topic); if (topic_bias != profile.topic_bias.end()) score += topic_bias->second;
    const int64_t ts = item.updated_at_ms > 0 ? item.updated_at_ms : item.created_at_ms;
    const float aging_cap = profile.weights.aging_cap.value_or(0.5f);
    if (now > ts && ts > 0 && aging_cap > 0) {
        const float age = static_cast<float>(static_cast<double>(now - ts) / 3600000.0) * profile.weights.aging_rate_per_hour;
        score += std::clamp(age, -aging_cap, aging_cap);
    }
    if (profile.noise.amplitude > 0) {
        const int64_t window = profile.noise.window_ms;
        const uint64_t bucket = window > 0 && now > 0 ? static_cast<uint64_t>(now / window) : 0ULL;
        uint64_t x = profile.noise.seed ^ (static_cast<uint64_t>(item.intention_id) * 0x9E3779B97F4A7C15ULL) ^ (bucket * 0xBF58476D1CE4E5B9ULL);
        x += 0x9E3779B97F4A7C15ULL; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL; x ^= x >> 31;
        score += profile.noise.amplitude * static_cast<float>(static_cast<double>(x >> 11) * (2.0 / 9007199254740992.0) - 1.0);
    }
    if (urgency_hook_) { const float delta = urgency_hook_(item, goal, now); if (std::isfinite(delta)) score += delta; }
    return score;
}
void VoluntasEngine::rollup_waiting_parent_locked(GoalId id, int64_t now) {
    auto parent = store_->get_goal(id);
    if (!parent || parent->status != GoalStatus::WaitingChildren) return;
    const auto children = store_->list_goals(false, id);
    if (children.empty()) return;
    bool achieved = false;
    for (const auto& child : children) { if (is_open_goal_status(child.status)) return; achieved = achieved || child.status == GoalStatus::Achieved; }
    parent->status = achieved ? GoalStatus::InProgress : GoalStatus::Blocked;
    parent->blocked_reason = achieved ? std::string{} : "children_cancelled";
    if (now > 0) parent->updated_at_ms = now;
    (void)store_->update_goal(*parent);
}
std::vector<IntentionId> VoluntasEngine::propagate_cancellations_locked(int64_t now) {
    std::vector<IntentionId> cancelled;
    const auto goals = store_->list_goals(false, -1);
    auto intentions = store_->list_intentions(false);
    std::unordered_map<GoalId, GoalRecord> by_goal;
    std::unordered_map<IntentionId, IntentionStatus> status;
    for (const auto& goal : goals) by_goal.emplace(goal.goal_id, goal);
    for (const auto& item : intentions) status[item.intention_id] = item.status;
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& item : intentions) {
            if (!is_open_intention_status(item.status)) continue;
            bool cancel = goal_tree_cancelled(item.linked_goal_id, by_goal);
            for (const auto dependency : item.depends_on) {
                const auto found = status.find(dependency);
                if (found != status.end() && found->second == IntentionStatus::Cancelled) { cancel = true; break; }
            }
            if (!cancel) continue;
            item.status = IntentionStatus::Cancelled;
            if (now > 0) item.updated_at_ms = now;
            (void)store_->update_intention(item);
            status[item.intention_id] = IntentionStatus::Cancelled;
            cancelled.push_back(item.intention_id); changed = true;
        }
    }
    return cancelled;
}
IntentionId VoluntasEngine::register_intention(AgendaItem item) {
    std::lock_guard<std::mutex> lock(mutex_); const auto id = store_->create_intention(std::move(item));
    if (id > 0) (void)propagate_cancellations_locked(0);
    return id;
}
bool VoluntasEngine::update_status(IntentionId id, IntentionStatus value, int64_t now) {
    std::lock_guard<std::mutex> lock(mutex_); auto item = store_->get_intention(id); if (!item) return false;
    item->status = value; if (now > 0) item->updated_at_ms = now;
    const bool ok = store_->update_intention(*item);
    if (ok && value == IntentionStatus::Cancelled) (void)propagate_cancellations_locked(now);
    return ok;
}
std::optional<AgendaItem> VoluntasEngine::get_intention(IntentionId id) const { std::lock_guard<std::mutex> lock(mutex_); return store_->get_intention(id); }
std::vector<AgendaItem> VoluntasEngine::list_intentions(bool active) const { std::lock_guard<std::mutex> lock(mutex_); return store_->list_intentions(active); }
GoalId VoluntasEngine::create_goal(GoalRecord goal) { std::lock_guard<std::mutex> lock(mutex_); return store_->create_goal(std::move(goal)); }
bool VoluntasEngine::update_goal(const GoalRecord& goal) {
    std::lock_guard<std::mutex> lock(mutex_); const bool ok = store_->update_goal(goal); if (!ok) return false;
    if (goal.status == GoalStatus::Cancelled) (void)propagate_cancellations_locked(goal.updated_at_ms);
    if (!is_open_goal_status(goal.status) && goal.parent_goal_id > 0) rollup_waiting_parent_locked(goal.parent_goal_id, goal.updated_at_ms);
    return true;
}
std::optional<GoalRecord> VoluntasEngine::get_goal(GoalId id) const { std::lock_guard<std::mutex> lock(mutex_); return store_->get_goal(id); }
std::vector<GoalRecord> VoluntasEngine::list_goals(bool open, GoalId parent) const { std::lock_guard<std::mutex> lock(mutex_); return store_->list_goals(open, parent); }
SelectResult VoluntasEngine::select_next(int64_t now, const std::string& session) {
    std::lock_guard<std::mutex> lock(mutex_); SelectResult result;
    result.cascade_cancelled_ids = propagate_cancellations_locked(now);
    const auto goals = store_->list_goals(false, -1); const auto items = store_->list_intentions(false);
    std::unordered_map<GoalId, GoalRecord> by_goal; std::unordered_map<IntentionId, IntentionStatus> status;
    for (const auto& goal : goals) by_goal.emplace(goal.goal_id, goal);
    for (const auto& item : items) status[item.intention_id] = item.status;
    auto ready = [&](const AgendaItem& item) { for (const auto dep : item.depends_on) { const auto it = status.find(dep); if (it == status.end() || it->second != IntentionStatus::Fulfilled) return false; } return true; };
    const auto profile = merge_profiles_locked();
    struct Candidate { const AgendaItem* item; float score; };
    std::vector<Candidate> forced, normal;
    for (const auto& item : items) {
        if (!is_open_intention_status(item.status)) continue;
        const auto git = by_goal.find(item.linked_goal_id); const GoalRecord* goal = git == by_goal.end() ? nullptr : &git->second;
        const bool persistent = item.horizon == GoalHorizon::Persistent || (goal && goal->horizon == GoalHorizon::Persistent);
        if (!persistent && !session.empty() && !item.session_id.empty() && item.session_id != session) continue;
        if (item.status == IntentionStatus::Deferred && item.defer_until_ms > 0 && (!result.earliest_wake_ms || item.defer_until_ms < result.earliest_wake_ms)) result.earliest_wake_ms = item.defer_until_ms;
        if (item.paused || goal_tree_suppressed(item.linked_goal_id, by_goal)) continue;
        if (item.kind == IntentionKind::AdvanceGoal && direct_advance_blocked(item.linked_goal_id, by_goal)) continue;
        if (!ready(item)) continue;
        const float score = compute_effective_urgency_locked(item, goal, profile, now);
        if (item.status == IntentionStatus::Deferred) { if (item.defer_until_ms > 0 && now > 0 && now >= item.defer_until_ms) forced.push_back({&item, score}); continue; }
        normal.push_back({&item, score});
    }
    const auto order = [](const Candidate& a, const Candidate& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.item->sequence_order != b.item->sequence_order) return a.item->sequence_order < b.item->sequence_order;
        return a.item->intention_id < b.item->intention_id;
    };
    if (!forced.empty()) {
        std::sort(forced.begin(), forced.end(), [&](const Candidate& a, const Candidate& b) { return a.item->defer_until_ms != b.item->defer_until_ms ? a.item->defer_until_ms < b.item->defer_until_ms : order(a,b); });
        result.has_selection = true; result.forced_by_timeout = true; result.intention = *forced.front().item;
    } else if (!normal.empty()) { std::sort(normal.begin(), normal.end(), order); result.has_selection = true; result.intention = *normal.front().item; }
    return result;
}
DirectiveResult VoluntasEngine::apply_directive(const DirectiveRequest& req) {
    DirectiveResult result; result.applied_directive = req.directive; result.target_goal_id = req.target_goal_id;
    if (req.directive == WorkDirective::None) { result.accepted = true; result.message = "no-op directive"; return result; }
    std::lock_guard<std::mutex> lock(mutex_); const auto all_goals = store_->list_goals(false, -1);
    const auto tree = req.target_goal_id > 0 ? collect_goal_tree(req.target_goal_id, all_goals) : std::unordered_set<GoalId>{};
    size_t affected = 0; std::vector<GoalId> cancelled_parents;
    for (auto goal : all_goals) {
        if (!is_open_goal_status(goal.status)) continue;
        if (req.target_goal_id > 0 ? !tree.count(goal.goal_id) : (!req.session_id.empty() && !goal.session_id.empty() && goal.session_id != req.session_id)) continue;
        if (req.directive == WorkDirective::Pause) goal.paused = true;
        else if (req.directive == WorkDirective::Resume) goal.paused = false;
        else if (req.directive == WorkDirective::Cancel) goal.status = GoalStatus::Cancelled;
        else if (req.directive == WorkDirective::Revise && (req.target_goal_id == 0 || goal.goal_id == req.target_goal_id) && !req.note.empty()) goal.description = goal.description.empty() ? req.note : goal.description + "\n" + req.note;
        else continue;
        if (req.now_ms > 0) goal.updated_at_ms = req.now_ms;
        if (store_->update_goal(goal)) {
            ++affected;
            if (req.directive == WorkDirective::Cancel && goal.parent_goal_id > 0 && !tree.count(goal.parent_goal_id)) cancelled_parents.push_back(goal.parent_goal_id);
        }
    }
    auto intentions = store_->list_intentions(true);
    for (auto& item : intentions) {
        if (req.target_goal_id > 0 ? !tree.count(item.linked_goal_id) : (!req.session_id.empty() && !item.session_id.empty() && item.session_id != req.session_id)) continue;
        if (req.directive == WorkDirective::Pause) item.paused = true;
        else if (req.directive == WorkDirective::Resume) item.paused = false;
        else if (req.directive == WorkDirective::Cancel) item.status = IntentionStatus::Cancelled;
        else if (req.directive == WorkDirective::Revise && !req.note.empty()) item.cue_text = req.note;
        else continue;
        if (req.now_ms > 0) item.updated_at_ms = req.now_ms;
        if (store_->update_intention(item)) ++affected;
    }
    if (req.directive == WorkDirective::Revise && !req.note.empty() && affected > 0) { WorkRevision rev; rev.goal_id=req.target_goal_id;rev.session_id=req.session_id;rev.note=req.note;rev.created_at_ms=req.now_ms;(void)store_->add_revision(std::move(rev)); }
    if (req.directive == WorkDirective::Cancel) { (void)propagate_cancellations_locked(req.now_ms); for (const auto id : cancelled_parents) rollup_waiting_parent_locked(id, req.now_ms); }
    result.accepted = affected > 0; result.message = result.accepted ? "directive applied" : "no matching open intention or goal"; return result;
}
size_t VoluntasEngine::wake_knowledge_gap(const std::string& topic, int64_t now) {
    std::lock_guard<std::mutex> lock(mutex_); auto goals = store_->list_goals(true, -1); const auto intentions = store_->list_intentions(true);
    std::unordered_set<GoalId> has_advance; for (const auto& item : intentions) if (item.kind == IntentionKind::AdvanceGoal && item.linked_goal_id > 0) has_advance.insert(item.linked_goal_id);
    size_t count = 0;
    for (auto& goal : goals) {
        if (goal.status != GoalStatus::Blocked || goal.blocked_reason != "knowledge_gap" || (!topic.empty() && goal.topic_id != topic)) continue;
        goal.status = GoalStatus::InProgress; goal.blocked_reason.clear(); if (now > 0) goal.updated_at_ms = now; if (!store_->update_goal(goal)) continue;
        if (!has_advance.count(goal.goal_id)) { AgendaItem item; item.kind=IntentionKind::AdvanceGoal;item.status=IntentionStatus::Pending;item.linked_goal_id=goal.goal_id;item.session_id=goal.session_id;item.horizon=goal.horizon;item.topic_id=goal.topic_id;item.cue_text=goal.title;item.urgency=goal.urgency;item.importance=goal.importance;item.created_at_ms=now;item.updated_at_ms=now;if(store_->create_intention(std::move(item))>0)has_advance.insert(goal.goal_id); }
        ++count;
    }
    return count;
}
std::vector<WorkRevision> VoluntasEngine::list_revisions(GoalId id) const { std::lock_guard<std::mutex> lock(mutex_); return store_->list_revisions(id); }
PruneResult VoluntasEngine::prune_closed(const PruneOptions& options) {
    std::lock_guard<std::mutex> lock(mutex_); const auto intentions = store_->prune_intentions(options); const auto goals = store_->prune_goals(options);
    return {intentions.pruned_intentions, goals.pruned_goals, intentions.skipped_referenced + goals.skipped_referenced};
}
ReplyEvaluation VoluntasEngine::evaluate_reply(const std::string& session_id, float social, int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_); const auto profile = merge_profiles_locked(); const auto policy = profile.reply_policy.value_or(ReplyPolicyConfig{});
    const auto goals = store_->list_goals(true, -1); const auto intentions = store_->list_intentions(true); std::unordered_map<GoalId,GoalRecord> by_goal;
    for (const auto& goal : goals) by_goal.emplace(goal.goal_id,goal);
    float pressure = 0.0f;
    for (const auto& item : intentions) {
        if (item.status == IntentionStatus::Deferred && item.kind == IntentionKind::ReplyUser && item.defer_until_ms > 0 && now > 0 && now >= item.defer_until_ms && (session_id.empty() || item.session_id.empty() || item.session_id == session_id)) return {ReplyDecisionKind::ReplyNow,0,"voluntas_reply_timeout_due"};
        if (item.paused || goal_tree_suppressed(item.linked_goal_id,by_goal)) continue;
        const auto it=by_goal.find(item.linked_goal_id);const GoalRecord* goal=it==by_goal.end()?nullptr:&it->second;
        const bool persistent=item.horizon==GoalHorizon::Persistent||(goal&&goal->horizon==GoalHorizon::Persistent);
        if(!persistent&&!session_id.empty()&&!item.session_id.empty()&&item.session_id!=session_id)continue;
        if(item.kind==IntentionKind::AdvanceGoal&&!direct_advance_blocked(item.linked_goal_id,by_goal))pressure=std::max(pressure,compute_effective_urgency_locked(item,goal,profile,now));
    }
    for(const auto&goal:goals){if(goal.status!=GoalStatus::InProgress||goal_tree_suppressed(goal.goal_id,by_goal))continue;if(goal.horizon!=GoalHorizon::Persistent&&!session_id.empty()&&!goal.session_id.empty()&&goal.session_id!=session_id)continue;pressure=std::max(pressure,profile.weights.urgency_weight.value_or(1.0f)*goal.urgency+profile.weights.importance_weight*goal.importance);}
    if(policy.reply_now_threshold<=0&&policy.defer_threshold<=0&&policy.active_goal_suppression<=0)return {ReplyDecisionKind::ReplyNow,0,"voluntas_default_reply_now"};
    float drive=social*(1.0f+profile.weights.social_weight);const auto kb=profile.kind_bias.find(IntentionKind::ReplyUser);if(kb!=profile.kind_bias.end())drive+=kb->second;drive-=policy.active_goal_suppression*std::max(0.0f,pressure);
    if(drive>=policy.reply_now_threshold)return {ReplyDecisionKind::ReplyNow,0,"voluntas_policy_reply_now"};
    if(drive>=policy.defer_threshold){const int64_t d=policy.max_defer_ms>0?std::min(policy.default_defer_ms>0?policy.default_defer_ms:policy.max_defer_ms,policy.max_defer_ms):policy.default_defer_ms;return {ReplyDecisionKind::DeferReply,std::max<int64_t>(0,d),"voluntas_policy_defer_reply"};}
    return {ReplyDecisionKind::NoReply,0,"voluntas_policy_no_reply"};
}
AgendaSnapshot VoluntasEngine::snapshot(int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_); AgendaSnapshot snap; const auto goals=store_->list_goals(true,-1);const auto intentions=store_->list_intentions(true);std::unordered_map<GoalId,GoalRecord> by_goal;
    for(const auto&goal:goals)by_goal.emplace(goal.goal_id,goal);
    const auto profile=merge_profiles_locked();const GoalRecord*top_goal=nullptr;float top_goal_score=-1e30f;
    for(const auto&goal:goals){++snap.open_goals_count;if(goal.status==GoalStatus::Blocked)++snap.blocked_goals_count;if(goal_tree_suppressed(goal.goal_id,by_goal)||goal.status==GoalStatus::Blocked||goal.status==GoalStatus::WaitingChildren)continue;float score=profile.weights.urgency_weight.value_or(1.0f)*goal.urgency+profile.weights.importance_weight*goal.importance+(goal.horizon==GoalHorizon::Persistent?profile.weights.persistent_goal_bias:0);const auto b=profile.topic_bias.find(goal.topic_id);if(b!=profile.topic_bias.end())score+=b->second;if(!top_goal||score>top_goal_score){top_goal=&goal;top_goal_score=score;}}
    const AgendaItem*top_item=nullptr;float top_item_score=-1e30f;
    for(const auto&item:intentions){if(item.status==IntentionStatus::Deferred){++snap.deferred_intentions_count;if(item.kind==IntentionKind::ReplyUser){snap.reply_deferred=true;if(item.defer_until_ms>0){if(!snap.next_wake_ms||item.defer_until_ms<snap.next_wake_ms)snap.next_wake_ms=item.defer_until_ms;if(now>0&&now>=item.defer_until_ms)snap.forced_by_timeout=true;}}}else if(!item.paused&&!goal_tree_suppressed(item.linked_goal_id,by_goal))++snap.active_intentions_count;
        if(item.kind==IntentionKind::AdvanceGoal&&item.linked_goal_id>0&&!item.paused&&!goal_tree_suppressed(item.linked_goal_id,by_goal)){const auto it=by_goal.find(item.linked_goal_id);const GoalRecord*goal=it==by_goal.end()?nullptr:&it->second;const float score=compute_effective_urgency_locked(item,goal,profile,now);if(!top_item||score>top_item_score){top_item=&item;top_item_score=score;}}}
    if(top_goal){snap.has_active_goal=true;snap.active_goal_id=top_goal->goal_id;snap.active_goal_title=top_goal->title;}else if(top_item){snap.has_active_goal=true;snap.active_goal_id=top_item->linked_goal_id;snap.active_goal_title=top_item->cue_text;}return snap;
}
void VoluntasEngine::clear() { std::lock_guard<std::mutex> lock(mutex_); store_->clear(); }
} // namespace simulacrum::consilium::voluntas
```

## File: submodules/voluntas/orchestration/voluntas-runtime/tests/test_voluntas_runtime.cpp
```cpp
#include "consilium/voluntas/voluntas_engine.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::consilium::voluntas;
namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() /
            ("consilium-voluntas-rt-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() { std::error_code error; std::filesystem::remove_all(path, error); }
};

void test_dependency_gate_and_timeout_priority() {
    VoluntasEngine engine;
    AgendaItem first; first.kind = IntentionKind::AdvanceGoal; first.cue_text = "read";
    first.urgency = .4f;
    const auto first_id = engine.register_intention(first);
    AgendaItem second; second.kind = IntentionKind::AdvanceGoal; second.cue_text = "patch";
    second.depends_on = {first_id}; second.urgency = .9f;
    const auto second_id = engine.register_intention(second);
    AgendaItem deferred; deferred.kind = IntentionKind::ReplyUser;
    deferred.status = IntentionStatus::Deferred; deferred.defer_until_ms = 5000;
    const auto reply_id = engine.register_intention(deferred);
    auto selected = engine.select_next(1000);
    require(selected.has_selection && selected.intention.intention_id == first_id &&
            !selected.forced_by_timeout && selected.earliest_wake_ms == 5000,
            "dependency gate and earliest wake");
    require(engine.update_status(first_id, IntentionStatus::Fulfilled, 1500), "fulfill prerequisite");
    selected = engine.select_next(2000);
    require(selected.has_selection && selected.intention.intention_id == second_id &&
            !selected.forced_by_timeout, "dependent selected after fulfillment");
    selected = engine.select_next(5000);
    require(selected.has_selection && selected.intention.intention_id == reply_id &&
            selected.forced_by_timeout, "expired deferred item takes priority");
}

void test_transitive_cancellation() {
    VoluntasEngine engine;
    AgendaItem a; const auto a_id = engine.register_intention(a);
    AgendaItem b; b.depends_on = {a_id}; const auto b_id = engine.register_intention(b);
    AgendaItem c; c.depends_on = {b_id}; const auto c_id = engine.register_intention(c);
    require(engine.update_status(a_id, IntentionStatus::Cancelled, 200), "cancel root intention");
    require(engine.get_intention(b_id)->status == IntentionStatus::Cancelled, "cancel direct dependent");
    require(engine.get_intention(c_id)->status == IntentionStatus::Cancelled, "cancel transitive dependent");
    const auto selected = engine.select_next(300);
    require(!selected.has_selection, "no cancelled work selected");
}

void test_goal_directives_revisions_and_sqlite() {
    TempDir temp;
    const auto path = (temp.path / "agenda.sqlite").string();
    GoalId root_id = 0, child_id = 0;
    IntentionId child_intention_id = 0;
    {
        VoluntasEngine engine;
        std::string error;
        require(engine.open_sqlite(path, &error), "open sqlite: " + error);
        GoalRecord root; root.session_id = "s1"; root.topic_id = "T-CODE";
        root.title = "repair"; root.status = GoalStatus::WaitingChildren; root.urgency = .9f;
        root_id = engine.create_goal(root);
        GoalRecord child; child.parent_goal_id = root_id; child.session_id = "s1";
        child.topic_id = "T-CODE"; child.title = "test"; child.status = GoalStatus::InProgress;
        child_id = engine.create_goal(child);
        AgendaItem root_item; root_item.linked_goal_id = root_id;
        root_item.kind = IntentionKind::AdvanceGoal; root_item.session_id = "s1";
        root_item.cue_text = "join"; root_item.urgency = .95f;
        (void)engine.register_intention(root_item);
        AgendaItem child_item; child_item.linked_goal_id = child_id;
        child_item.kind = IntentionKind::AdvanceGoal; child_item.session_id = "s1";
        child_item.cue_text = "test"; child_item.urgency = .5f;
        child_intention_id = engine.register_intention(child_item);
        auto selected = engine.select_next(1000, "s1");
        require(selected.has_selection && selected.intention.intention_id == child_intention_id,
                "WaitingChildren root allows child work");
        require(engine.apply_directive({WorkDirective::Pause, root_id, "s1", "", 1100}).accepted,
                "pause root");
        require(!engine.select_next(1100, "s1").has_selection, "paused root suppresses subtree");
        require(engine.apply_directive({WorkDirective::Revise, root_id, "s1", "add ASan", 1200}).accepted,
                "revise root");
        require(engine.list_revisions(root_id).size() == 1, "revision recorded");
        require(engine.apply_directive({WorkDirective::Resume, root_id, "s1", "", 1300}).accepted,
                "resume root");
        selected = engine.select_next(1300, "s1");
        require(selected.has_selection && selected.intention.intention_id == child_intention_id,
                "resume restores child scheduling");
    }
    {
        VoluntasEngine engine;
        require(engine.open_sqlite(path), "reopen database");
        require(engine.list_revisions(root_id).size() == 1, "revision survives reopen");
        require(engine.apply_directive({WorkDirective::Cancel, root_id, "s1", "", 1400}).accepted,
                "cancel root");
        require(engine.get_goal(child_id)->status == GoalStatus::Cancelled, "cancel child goal");
        require(engine.get_intention(child_intention_id)->status == IntentionStatus::Cancelled,
                "cancel child intention");
    }
}

void test_topic_scoped_knowledge_gap_wakeup() {
    VoluntasEngine engine;
    auto add_goal = [&](const std::string& title, const std::string& topic, const std::string& reason) {
        GoalRecord goal; goal.title = title; goal.topic_id = topic;
        goal.status = GoalStatus::Blocked; goal.blocked_reason = reason;
        const auto id = engine.create_goal(goal);
        AgendaItem item; item.kind = IntentionKind::AdvanceGoal; item.linked_goal_id = id;
        item.topic_id = topic; item.cue_text = title; (void)engine.register_intention(item);
        return id;
    };
    const auto matching = add_goal("RAM", "T-RAM", "knowledge_gap");
    const auto other_topic = add_goal("other", "T-OTHER", "knowledge_gap");
    const auto other_reason = add_goal("loop", "T-RAM", "anti_loop_guard");
    require(!engine.select_next(100).has_selection, "blocked goal cannot be selected");
    require(engine.wake_knowledge_gap("T-RAM", 200) == 1, "wake only matching topic and reason");
    require(engine.get_goal(matching)->status == GoalStatus::InProgress, "matching goal resumed");
    require(engine.get_goal(other_topic)->status == GoalStatus::Blocked &&
            engine.get_goal(other_reason)->status == GoalStatus::Blocked, "other blockers unchanged");
    size_t advance_count = 0;
    for (const auto& item : engine.list_intentions(true))
        if (item.linked_goal_id == matching && item.kind == IntentionKind::AdvanceGoal) ++advance_count;
    require(advance_count == 1, "existing AdvanceGoal intention is reused");
    const auto selected = engine.select_next(250);
    require(selected.has_selection && selected.intention.linked_goal_id == matching,
            "woken goal becomes schedulable");
}

void test_read_only_snapshot_and_reply_contract() {
    VoluntasEngine engine;
    GoalRecord goal;
    goal.title = "active goal";
    goal.status = GoalStatus::InProgress;
    const auto goal_id = engine.create_goal(goal);
    AgendaItem advance;
    advance.kind = IntentionKind::AdvanceGoal;
    advance.status = IntentionStatus::Active;
    advance.linked_goal_id = goal_id;
    advance.cue_text = "continue work";
    advance.urgency = .8f;
    const auto advance_id = engine.register_intention(advance);
    AgendaItem reply;
    reply.kind = IntentionKind::ReplyUser;
    reply.status = IntentionStatus::Deferred;
    reply.defer_until_ms = 900;
    const auto reply_id = engine.register_intention(reply);

    const auto snapshot = engine.snapshot(500);
    require(snapshot.has_active_goal && snapshot.active_goal_id == goal_id &&
            snapshot.active_goal_title == goal.title, "snapshot projects active goal");
    require(snapshot.active_intentions_count == 1 && snapshot.deferred_intentions_count == 1 &&
            snapshot.reply_deferred && snapshot.next_wake_ms == 900 &&
            !snapshot.forced_by_timeout, "snapshot reports agenda and reply deadline");
    require(engine.snapshot(900).forced_by_timeout, "snapshot marks expired reply deadline");
    require(engine.get_intention(advance_id).has_value() &&
            engine.list_intentions(true).size() == 2 &&
            engine.list_goals(true).size() == 1, "read-only list/get accessors");
    require(engine.evaluate_reply("default", .5f, 900).decision == ReplyDecisionKind::ReplyNow,
            "default reply evaluation remains available");
    require(engine.update_status(reply_id, IntentionStatus::Fulfilled, 950), "fulfill reply");
    require(!engine.snapshot(950).reply_deferred, "fulfilled reply no longer deferred");
}

void test_prune_closed_respects_open_dependencies() {
    VoluntasEngine engine;
    GoalRecord closed; closed.title = "finished"; closed.status = GoalStatus::Achieved;
    closed.created_at_ms = 100; closed.updated_at_ms = 100;
    const auto goal_id = engine.create_goal(closed);
    AgendaItem prerequisite; prerequisite.linked_goal_id = goal_id;
    prerequisite.created_at_ms = 100; prerequisite.updated_at_ms = 100;
    const auto prerequisite_id = engine.register_intention(prerequisite);
    require(engine.update_status(prerequisite_id, IntentionStatus::Fulfilled, 150), "fulfill prerequisite");
    AgendaItem waiting; waiting.depends_on = {prerequisite_id}; waiting.created_at_ms = 200;
    const auto waiting_id = engine.register_intention(waiting);
    PruneOptions options; options.now_ms = 1000; options.min_age_ms = 200;
    auto result = engine.prune_closed(options);
    require(result.pruned_intentions == 0 && result.pruned_goals == 1 && result.skipped_referenced == 1,
            "open dependency retains fulfilled prerequisite");
    require(engine.get_intention(prerequisite_id).has_value() && !engine.get_goal(goal_id),
            "prune removes only unreferenced closed goal");
    require(engine.select_next(1000).has_selection, "open dependent remains schedulable");
    require(engine.update_status(waiting_id, IntentionStatus::Fulfilled, 1100), "fulfill dependent");
    options.now_ms = 2000;
    result = engine.prune_closed(options);
    require(result.pruned_intentions == 2 && result.skipped_referenced == 0,
            "closed intention chain pruned after dependency closes");
}

void test_profile_layers_persistent_aging_noise_and_reply_policy() {
    VoluntasEngine engine;
    AgendaItem persistent; persistent.horizon=GoalHorizon::Persistent; persistent.session_id="s1";
    persistent.urgency=.25f; persistent.importance=.9f; persistent.created_at_ms=1000; persistent.updated_at_ms=1000;
    const auto persistent_id=engine.register_intention(persistent);
    AgendaItem session; session.session_id="s2"; session.topic_id="T-CHORE"; session.urgency=.55f; session.importance=.1f;
    session.created_at_ms=3601000; session.updated_at_ms=3601000;
    const auto session_id=engine.register_intention(session);
    require(engine.select_next(3601000,"s2").intention.intention_id==session_id,"session default urgency");
    UrgencyProfile base; base.weights.urgency_weight=.5f; base.weights.importance_weight=.6f;
    base.weights.aging_rate_per_hour=.1f; base.weights.aging_cap=.3f; base.weights.persistent_goal_bias=.15f;
    engine.set_urgency_profile_layer("persona",base);
    require(engine.select_next(3601000,"s2").intention.intention_id==persistent_id,"persistent urgency scoring");
    UrgencyProfile overlay; overlay.mode=ProfileLayerMode::Additive; overlay.topic_bias["T-CHORE"]=.8f;
    overlay.noise.amplitude=.02f; overlay.noise.seed=42; engine.set_urgency_profile_layer("emotion",overlay);
    auto merged=engine.effective_urgency_profile();
    require(std::abs(merged.weights.urgency_weight.value_or(0)-.5f)<1e-5f,"additive layer leaves urgency baseline unchanged");
    require(engine.select_next(3601000,"s2").intention.intention_id==session_id,"topic overlay affects ranking");
    engine.clear(); engine.clear_urgency_profile_layers();
    UrgencyProfile noise; noise.noise.amplitude=.2f; noise.noise.seed=777; noise.noise.window_ms=1000;
    engine.set_urgency_profile_layer("noise",noise);
    AgendaItem a; const auto a_id=engine.register_intention(a); const auto b_id=engine.register_intention(a);
    const auto first=engine.select_next(1100).intention.intention_id;
    require(first==engine.select_next(1900).intention.intention_id,"noise stable in window");
    bool changed_window=false;
    for(int64_t now=2000;now<=20000;now+=1000){
        const auto selection=engine.select_next(now);
        require(selection.has_selection&&(selection.intention.intention_id==a_id||selection.intention.intention_id==b_id),"noise selection is valid");
        if(selection.intention.intention_id!=first)changed_window=true;
    }
    require(changed_window,"noise varies across windows");
}

void test_reply_policy_additive_emotion_and_layer_management() {
    VoluntasEngine engine;
    GoalRecord goal; goal.status=GoalStatus::InProgress; goal.urgency=.9f;
    const auto goal_id=engine.create_goal(goal);
    AgendaItem work; work.kind=IntentionKind::AdvanceGoal; work.linked_goal_id=goal_id; work.urgency=.9f;
    (void)engine.register_intention(work);
    ReplyPolicyConfig policy; policy.reply_now_threshold=.6f; policy.defer_threshold=.15f;
    policy.active_goal_suppression=.5f; policy.default_defer_ms=4000; policy.max_defer_ms=10000;
    UrgencyProfile persona; persona.reply_policy=policy;
    persona.weights.social_weight=0.0f;
    engine.set_urgency_profile_layer("persona",persona);

    require(engine.evaluate_reply("default",.1f,100).decision==ReplyDecisionKind::NoReply,
            "low reply drive returns NoReply");
    const auto deferred=engine.evaluate_reply("default",.65f,100);
    require(deferred.decision==ReplyDecisionKind::DeferReply&&deferred.max_defer_ms==4000,
            "suppressed reply returns DeferReply");

    UrgencyProfile emotion; emotion.mode=ProfileLayerMode::Additive;
    emotion.weights.social_weight=1.0f;
    engine.set_urgency_profile_layer("emotion",emotion);
    const auto merged=engine.effective_urgency_profile();
    require(merged.weights.urgency_weight.has_value()&&
            std::abs(*merged.weights.urgency_weight-1.0f)<1e-5f&&
            std::abs(merged.weights.social_weight-1.0f)<1e-5f&&
            merged.reply_policy.has_value()&&
            merged.reply_policy->default_defer_ms==4000,
            "effective profile merges override and additive fields");
    require(engine.evaluate_reply("default",.65f,100).decision==ReplyDecisionKind::ReplyNow,
            "additive emotion social weight changes decision to ReplyNow");
    require(engine.remove_urgency_profile_layer("emotion"),"emotion layer removed");
    require(!engine.remove_urgency_profile_layer("emotion"),"removing absent layer reports false");
    require(engine.evaluate_reply("default",.65f,100).decision==ReplyDecisionKind::DeferReply,
            "removing emotion restores defer decision");
}

void test_waiting_children_auto_rollup() {
    VoluntasEngine engine; GoalRecord parent; parent.status=GoalStatus::WaitingChildren;
    const auto parent_id=engine.create_goal(parent); GoalRecord child; child.parent_goal_id=parent_id;
    child.status=GoalStatus::InProgress; const auto child_id=engine.create_goal(child);
    auto done=*engine.get_goal(child_id); done.status=GoalStatus::Achieved;
    require(engine.update_goal(done)&&engine.get_goal(parent_id)->status==GoalStatus::InProgress,"parent rollup after child achievement");
}
} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"dependency gate and timeout priority", test_dependency_gate_and_timeout_priority},
        {"transitive cancellation", test_transitive_cancellation},
        {"goal directives, revisions and SQLite", test_goal_directives_revisions_and_sqlite},
        {"topic-scoped knowledge-gap wakeup", test_topic_scoped_knowledge_gap_wakeup},
        {"read-only snapshot and reply contract", test_read_only_snapshot_and_reply_contract},
        {"prune closed respects open dependencies", test_prune_closed_respects_open_dependencies},
        {"profile layers, persistent urgency, noise and reply policy", test_profile_layers_persistent_aging_noise_and_reply_policy},
        {"reply policy additive emotion and layer management", test_reply_policy_additive_emotion_and_layer_management},
        {"WaitingChildren auto-rollup", test_waiting_children_auto_rollup},
    };
    size_t failures = 0;
    for (const auto& test : tests) {
        try { test.second(); std::cout << "[PASS] " << test.first << '\n'; }
        catch (const std::exception& error) {
            ++failures; std::cerr << "[FAIL] " << test.first << ": " << error.what() << '\n';
        }
    }
    std::cout << tests.size() - failures << " PASS, " << failures << " FAIL\n";
    return failures == 0 ? 0 : 1;
}
```

## File: submodules/voluntas/orchestration/voluntas-runtime/CMakeLists.txt
```
add_library(consilium-voluntas-runtime STATIC
    src/voluntas_engine.cpp
    include/consilium/voluntas/voluntas_engine.hpp
)
add_library(Simulacrum::Consilium::Voluntas::Runtime ALIAS consilium-voluntas-runtime)
add_library(Simulacrum::Consilium::Voluntas ALIAS consilium-voluntas-runtime)

target_include_directories(consilium-voluntas-runtime
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(consilium-voluntas-runtime
    PUBLIC Simulacrum::Consilium::Voluntas::Store
)
target_compile_features(consilium-voluntas-runtime PUBLIC cxx_std_17)
set_target_properties(consilium-voluntas-runtime PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_options(consilium-voluntas-runtime PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>
)

if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_voluntas_runtime_tests tests/test_voluntas_runtime.cpp)
    target_link_libraries(consilium_voluntas_runtime_tests
        PRIVATE Simulacrum::Consilium::Voluntas::Runtime
    )
    target_compile_features(consilium_voluntas_runtime_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_voluntas_runtime_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    )
    target_compile_options(consilium_voluntas_runtime_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>
    )
    add_test(NAME consilium_voluntas_runtime_tests COMMAND consilium_voluntas_runtime_tests)
endif()
```

## File: submodules/voluntas/primitives/agenda-store/include/consilium/voluntas/agenda_store.hpp
```cpp
#pragma once
#include "consilium/voluntas/voluntas_types.hpp"
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
struct sqlite3;
namespace simulacrum::consilium::voluntas {
struct SqliteHandleView{sqlite3*db=nullptr;std::mutex*mutex=nullptr;};
class IAgendaStore{public:virtual ~IAgendaStore()=default;virtual bool is_open()const=0;virtual GoalId create_goal(GoalRecord)=0;virtual bool update_goal(const GoalRecord&)=0;virtual std::optional<GoalRecord> get_goal(GoalId)const=0;virtual std::vector<GoalRecord> list_goals(bool open_only=true,GoalId parent_goal_id=-1)const=0;virtual IntentionId create_intention(AgendaItem)=0;virtual bool update_intention(const AgendaItem&)=0;virtual std::optional<AgendaItem> get_intention(IntentionId)const=0;virtual std::vector<AgendaItem> list_intentions(bool open_only=true)const=0;virtual int64_t add_revision(WorkRevision)=0;virtual std::vector<WorkRevision> list_revisions(GoalId goal_id=0)const=0;virtual PruneResult prune_intentions(const PruneOptions& options={})=0;virtual PruneResult prune_goals(const PruneOptions& options={})=0;virtual void clear()=0;};
class InMemoryAgendaStore final:public IAgendaStore{public:bool is_open()const override{return true;}GoalId create_goal(GoalRecord)override;bool update_goal(const GoalRecord&)override;std::optional<GoalRecord> get_goal(GoalId)const override;std::vector<GoalRecord> list_goals(bool=true,GoalId=-1)const override;IntentionId create_intention(AgendaItem)override;bool update_intention(const AgendaItem&)override;std::optional<AgendaItem> get_intention(IntentionId)const override;std::vector<AgendaItem> list_intentions(bool=true)const override;int64_t add_revision(WorkRevision)override;std::vector<WorkRevision> list_revisions(GoalId=0)const override;PruneResult prune_intentions(const PruneOptions& options={})override;PruneResult prune_goals(const PruneOptions& options={})override;void clear()override;private:mutable std::mutex mutex_;GoalId next_goal_id_=1;IntentionId next_intention_id_=1;int64_t next_revision_id_=1;std::unordered_map<GoalId,GoalRecord> goals_;std::unordered_map<IntentionId,AgendaItem> intentions_;std::vector<WorkRevision> revisions_;};
class SqliteAgendaStore final:public IAgendaStore{public:SqliteAgendaStore()=default;~SqliteAgendaStore()override;SqliteAgendaStore(const SqliteAgendaStore&)=delete;SqliteAgendaStore&operator=(const SqliteAgendaStore&)=delete;bool open(const std::string&,std::string*error_out=nullptr);bool attach(SqliteHandleView,std::string*error_out=nullptr);void close();bool is_open()const override;const std::string&last_error()const{return last_error_;}GoalId create_goal(GoalRecord)override;bool update_goal(const GoalRecord&)override;std::optional<GoalRecord> get_goal(GoalId)const override;std::vector<GoalRecord> list_goals(bool=true,GoalId=-1)const override;IntentionId create_intention(AgendaItem)override;bool update_intention(const AgendaItem&)override;std::optional<AgendaItem> get_intention(IntentionId)const override;std::vector<AgendaItem> list_intentions(bool=true)const override;int64_t add_revision(WorkRevision)override;std::vector<WorkRevision> list_revisions(GoalId=0)const override;PruneResult prune_intentions(const PruneOptions& options={})override;PruneResult prune_goals(const PruneOptions& options={})override;void clear()override;private:struct Stmt;mutable std::mutex owned_mutex_;sqlite3*db_=nullptr;std::mutex*db_mutex_=nullptr;bool owns_db_=false;mutable std::string last_error_;bool exec_locked(const char*,std::string* = nullptr)const;bool init_schema_locked(std::string*) ;void close_locked();std::vector<GoalId> load_goal_deps_locked(GoalId)const;std::vector<IntentionId> load_intention_deps_locked(IntentionId)const;bool replace_goal_deps_locked(GoalId,const std::vector<GoalId>&);bool replace_intention_deps_locked(IntentionId,const std::vector<IntentionId>&);};
}
```

## File: submodules/voluntas/primitives/agenda-store/src/agenda_store.cpp
```cpp
#include "consilium/voluntas/agenda_store.hpp"
#include <algorithm>
#include <filesystem>
#include <sqlite3.h>
#include <unordered_set>
#include <utility>

namespace simulacrum::consilium::voluntas {
namespace {
struct Statement {
    sqlite3_stmt* p = nullptr;
    ~Statement() {
        if (p) sqlite3_finalize(p);
    }
};

std::string text_col(sqlite3_stmt* s, int n) {
    const auto* p = reinterpret_cast<const char*>(sqlite3_column_text(s, n));
    return p ? std::string(p) : std::string{};
}

void bind_text(sqlite3_stmt* s, int n, const std::string& v) {
    sqlite3_bind_text(s, n, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
}

bool valid_goal(int x) {
    return x >= 0 && x <= static_cast<int>(GoalStatus::Cancelled);
}

bool valid_kind(int x) {
    return x >= 0 && x <= static_cast<int>(IntentionKind::MaintainMemory);
}

bool valid_status(int x) {
    return x >= 0 && x <= static_cast<int>(IntentionStatus::Cancelled);
}

bool valid_horizon(int x) {
    return x >= 0 && x <= static_cast<int>(GoalHorizon::Persistent);
}

int64_t effective_timestamp(int64_t updated_at_ms, int64_t created_at_ms) noexcept {
    return updated_at_ms > 0 ? updated_at_ms : created_at_ms;
}

bool prunable(IntentionStatus status, const PruneOptions& options) noexcept {
    return (status == IntentionStatus::Fulfilled && options.include_fulfilled) ||
           (status == IntentionStatus::Cancelled && options.include_cancelled);
}

bool prunable(GoalStatus status, const PruneOptions& options) noexcept {
    return (status == GoalStatus::Achieved && options.include_fulfilled) ||
           (status == GoalStatus::Cancelled && options.include_cancelled);
}

bool age_eligible(int64_t timestamp, const PruneOptions& options) noexcept {
    return options.min_age_ms <= 0 || timestamp <= options.now_ms - options.min_age_ms;
}

bool prune_precheck(const PruneOptions& options) noexcept {
    return (options.include_fulfilled || options.include_cancelled) &&
           (options.min_age_ms <= 0 || options.now_ms > 0);
}

template <typename Id>
struct PruneCandidate {
    Id id;
    int64_t timestamp;
};
}
struct SqliteAgendaStore::Stmt {
    sqlite3_stmt* p = nullptr;
    ~Stmt() {
        if (p) sqlite3_finalize(p);
    }
};
GoalId InMemoryAgendaStore::create_goal(GoalRecord g) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (g.goal_id <= 0) g.goal_id = next_goal_id_++;
    else next_goal_id_ = std::max(next_goal_id_, g.goal_id + 1);
    const auto id = g.goal_id;
    goals_[id] = std::move(g);
    return id;
}
bool InMemoryAgendaStore::update_goal(const GoalRecord& g) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = goals_.find(g.goal_id);
    if (it == goals_.end()) return false;
    it->second = g;
    return true;
}
std::optional<GoalRecord> InMemoryAgendaStore::get_goal(GoalId id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = goals_.find(id);
    return it == goals_.end() ? std::nullopt : std::optional<GoalRecord>(it->second);
}
std::vector<GoalRecord> InMemoryAgendaStore::list_goals(bool open, GoalId parent) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<GoalRecord> result;
    for (const auto& entry : goals_) {
        if ((!open || is_open_goal_status(entry.second.status)) &&
            (parent < 0 || entry.second.parent_goal_id == parent)) {
            result.push_back(entry.second);
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.urgency != b.urgency ? a.urgency > b.urgency : a.goal_id < b.goal_id;
    });
    return result;
}
IntentionId InMemoryAgendaStore::create_intention(AgendaItem a) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (a.intention_id <= 0) a.intention_id = next_intention_id_++;
    else next_intention_id_ = std::max(next_intention_id_, a.intention_id + 1);
    const auto id = a.intention_id;
    intentions_[id] = std::move(a);
    return id;
}
bool InMemoryAgendaStore::update_intention(const AgendaItem& a) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = intentions_.find(a.intention_id);
    if (it == intentions_.end()) return false;
    it->second = a;
    return true;
}
std::optional<AgendaItem> InMemoryAgendaStore::get_intention(IntentionId id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = intentions_.find(id);
    return it == intentions_.end() ? std::nullopt : std::optional<AgendaItem>(it->second);
}
std::vector<AgendaItem> InMemoryAgendaStore::list_intentions(bool open) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<AgendaItem> result;
    for (const auto& entry : intentions_) {
        if (!open || is_open_intention_status(entry.second.status)) result.push_back(entry.second);
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.urgency != b.urgency) return a.urgency > b.urgency;
        if (a.sequence_order != b.sequence_order) return a.sequence_order < b.sequence_order;
        return a.intention_id < b.intention_id;
    });
    return result;
}
int64_t InMemoryAgendaStore::add_revision(WorkRevision r) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (r.revision_id <= 0) r.revision_id = next_revision_id_++;
    else next_revision_id_ = std::max(next_revision_id_, r.revision_id + 1);
    const auto id = r.revision_id;
    revisions_.push_back(std::move(r));
    return id;
}
std::vector<WorkRevision> InMemoryAgendaStore::list_revisions(GoalId id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<WorkRevision> result;
    for (const auto& revision : revisions_) {
        if (id <= 0 || revision.goal_id == id) result.push_back(revision);
    }
    return result;
}
PruneResult InMemoryAgendaStore::prune_intentions(const PruneOptions& options) {
    PruneResult result;
    if (!prune_precheck(options)) return result;
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_set<IntentionId> referenced;
    if (options.keep_open_dependencies) {
        for (const auto& entry : intentions_) {
            if (!is_open_intention_status(entry.second.status)) continue;
            for (const auto dependency : entry.second.depends_on) referenced.insert(dependency);
        }
    }
    std::vector<PruneCandidate<IntentionId>> candidates;
    for (const auto& entry : intentions_) {
        const auto& item = entry.second;
        if (!prunable(item.status, options)) continue;
        const auto timestamp = effective_timestamp(item.updated_at_ms, item.created_at_ms);
        if (age_eligible(timestamp, options)) candidates.push_back({entry.first, timestamp});
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.timestamp != b.timestamp ? a.timestamp < b.timestamp : a.id < b.id;
    });
    std::unordered_set<IntentionId> removed;
    for (const auto& candidate : candidates) {
        if (options.max_items > 0 && result.pruned_intentions >= options.max_items) break;
        if (options.keep_open_dependencies && referenced.count(candidate.id)) {
            ++result.skipped_referenced;
            continue;
        }
        intentions_.erase(candidate.id);
        removed.insert(candidate.id);
        ++result.pruned_intentions;
    }
    if (!removed.empty()) {
        revisions_.erase(
            std::remove_if(revisions_.begin(), revisions_.end(), [&](const WorkRevision& revision) {
                return revision.goal_id == 0 && revision.intention_id > 0 &&
                       removed.count(revision.intention_id) > 0;
            }),
            revisions_.end());
    }
    return result;
}
PruneResult InMemoryAgendaStore::prune_goals(const PruneOptions& options) {
    PruneResult result;
    if (!prune_precheck(options)) return result;
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_set<GoalId> referenced;
    if (options.keep_open_dependencies) {
        for (const auto& entry : goals_) {
            const auto& goal = entry.second;
            if (!is_open_goal_status(goal.status)) continue;
            if (goal.parent_goal_id > 0) referenced.insert(goal.parent_goal_id);
            for (const auto dependency : goal.depends_on) referenced.insert(dependency);
        }
        for (const auto& entry : intentions_) {
            const auto& item = entry.second;
            if (is_open_intention_status(item.status) && item.linked_goal_id > 0)
                referenced.insert(item.linked_goal_id);
        }
    }
    std::vector<PruneCandidate<GoalId>> candidates;
    for (const auto& entry : goals_) {
        if (!prunable(entry.second.status, options)) continue;
        const auto timestamp = effective_timestamp(entry.second.updated_at_ms, entry.second.created_at_ms);
        if (age_eligible(timestamp, options)) candidates.push_back({entry.first, timestamp});
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.timestamp != b.timestamp ? a.timestamp < b.timestamp : a.id < b.id;
    });
    std::unordered_set<GoalId> removed;
    for (const auto& candidate : candidates) {
        if (options.max_items > 0 && result.pruned_goals >= options.max_items) break;
        if (options.keep_open_dependencies && referenced.count(candidate.id)) {
            ++result.skipped_referenced;
            continue;
        }
        goals_.erase(candidate.id);
        removed.insert(candidate.id);
        ++result.pruned_goals;
    }
    if (!removed.empty()) {
        revisions_.erase(
            std::remove_if(revisions_.begin(), revisions_.end(), [&](const WorkRevision& revision) {
                return revision.goal_id > 0 && removed.count(revision.goal_id) > 0;
            }),
            revisions_.end());
    }
    return result;
}

void InMemoryAgendaStore::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    goals_.clear();
    intentions_.clear();
    revisions_.clear();
}
SqliteAgendaStore::~SqliteAgendaStore() {
    close();
}

bool SqliteAgendaStore::exec_locked(const char* sql, std::string* err) const {
    if (!db_) {
        last_error_ = "database closed";
        if (err) *err = last_error_;
        return false;
    }
    char* error = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &error);
    if (rc == SQLITE_OK) return true;
    last_error_ = error ? error : sqlite3_errmsg(db_);
    sqlite3_free(error);
    if (err) *err = last_error_;
    return false;
}
bool SqliteAgendaStore::init_schema_locked(std::string* err) {
    if (!exec_locked("PRAGMA foreign_keys=ON; PRAGMA synchronous=NORMAL;", err)) return false;
    if (owns_db_ && !exec_locked("PRAGMA journal_mode=TRUNCATE;", err)) return false;

    const char* schema =
        "CREATE TABLE IF NOT EXISTS voluntas_goals("
        "goal_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "parent_goal_id INTEGER NOT NULL DEFAULT 0,"
        "session_id TEXT NOT NULL,"
        "topic_id TEXT NOT NULL DEFAULT '',"
        "title TEXT NOT NULL,"
        "description TEXT NOT NULL DEFAULT '',"
        "status INTEGER NOT NULL,"
        "horizon INTEGER NOT NULL DEFAULT 0,"
        "blocked_reason TEXT NOT NULL DEFAULT '',"
        "paused INTEGER NOT NULL DEFAULT 0,"
        "urgency REAL NOT NULL,"
        "importance REAL NOT NULL,"
        "created_at_ms INTEGER NOT NULL,"
        "updated_at_ms INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS idx_voluntas_goals_status "
        "ON voluntas_goals(status,parent_goal_id);"
        "CREATE TABLE IF NOT EXISTS voluntas_goal_deps("
        "goal_id INTEGER NOT NULL REFERENCES voluntas_goals(goal_id) ON DELETE CASCADE,"
        "depends_on_goal_id INTEGER NOT NULL,"
        "PRIMARY KEY(goal_id,depends_on_goal_id));"
        "CREATE TABLE IF NOT EXISTS voluntas_intentions("
        "intention_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "linked_goal_id INTEGER NOT NULL DEFAULT 0,"
        "kind INTEGER NOT NULL,"
        "status INTEGER NOT NULL,"
        "horizon INTEGER NOT NULL DEFAULT 0,"
        "session_id TEXT NOT NULL,"
        "topic_id TEXT NOT NULL DEFAULT '',"
        "cue_text TEXT NOT NULL DEFAULT '',"
        "batch_correlation_id TEXT NOT NULL DEFAULT '',"
        "external_emitted_id TEXT NOT NULL DEFAULT '',"
        "sequence_order INTEGER NOT NULL DEFAULT 0,"
        "urgency REAL NOT NULL,"
        "importance REAL NOT NULL,"
        "social_expectation REAL NOT NULL,"
        "defer_until_ms INTEGER NOT NULL DEFAULT 0,"
        "created_at_ms INTEGER NOT NULL,"
        "updated_at_ms INTEGER NOT NULL,"
        "paused INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX IF NOT EXISTS idx_voluntas_intentions_status "
        "ON voluntas_intentions(status,linked_goal_id);"
        "CREATE TABLE IF NOT EXISTS voluntas_intention_deps("
        "intention_id INTEGER NOT NULL REFERENCES voluntas_intentions(intention_id) ON DELETE CASCADE,"
        "depends_on_intention_id INTEGER NOT NULL,"
        "PRIMARY KEY(intention_id,depends_on_intention_id));"
        "CREATE TABLE IF NOT EXISTS voluntas_revisions("
        "revision_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "goal_id INTEGER NOT NULL DEFAULT 0,"
        "intention_id INTEGER NOT NULL DEFAULT 0,"
        "session_id TEXT NOT NULL DEFAULT '',"
        "note TEXT NOT NULL,"
        "created_at_ms INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS idx_voluntas_revisions_goal "
        "ON voluntas_revisions(goal_id,revision_id);";
    if (!exec_locked(schema, err)) return false;

    const auto ensure_horizon_column = [&](const char* table) {
        const std::string pragma = std::string("PRAGMA table_info(") + table + ")";
        Stmt statement;
        if (sqlite3_prepare_v2(db_, pragma.c_str(), -1, &statement.p, nullptr) != SQLITE_OK) {
            last_error_ = sqlite3_errmsg(db_);
            if (err) *err = last_error_;
            return false;
        }
        bool found = false;
        while (sqlite3_step(statement.p) == SQLITE_ROW) {
            if (text_col(statement.p, 1) == "horizon") {
                found = true;
                break;
            }
        }
        if (found) return true;

        const std::string alter = std::string("ALTER TABLE ") + table +
                                  " ADD COLUMN horizon INTEGER NOT NULL DEFAULT 0";
        return exec_locked(alter.c_str(), err);
    };

    return ensure_horizon_column("voluntas_goals") &&
           ensure_horizon_column("voluntas_intentions");
}
void SqliteAgendaStore::close_locked() {
    if (db_ && owns_db_) sqlite3_close_v2(db_);
    db_ = nullptr;
    db_mutex_ = nullptr;
    owns_db_ = false;
}
bool SqliteAgendaStore::open(const std::string& path, std::string* err) {
    if (path.empty()) {
        last_error_ = "db_path cannot be empty";
        if (err) *err = last_error_;
        return false;
    }
    if (path != ":memory:") {
        std::error_code error;
        const auto parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, error);
        if (error) {
            last_error_ = error.message();
            if (err) *err = last_error_;
            return false;
        }
    }

    std::lock_guard<std::mutex> lock(owned_mutex_);
    close_locked();
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(
        path.c_str(), &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK || !raw) {
        last_error_ = raw ? sqlite3_errmsg(raw) : "sqlite open failed";
        if (raw) sqlite3_close_v2(raw);
        if (err) *err = last_error_;
        return false;
    }
    sqlite3_busy_timeout(raw, 3000);
    db_ = raw;
    db_mutex_ = &owned_mutex_;
    owns_db_ = true;
    if (!init_schema_locked(err)) {
        close_locked();
        return false;
    }
    return true;
}
bool SqliteAgendaStore::attach(SqliteHandleView handle, std::string* err) {
    if (!handle.db || !handle.mutex) {
        last_error_ = "invalid borrowed sqlite handle";
        if (err) *err = last_error_;
        return false;
    }
    close();
    std::lock_guard<std::mutex> lock(*handle.mutex);
    db_ = handle.db;
    db_mutex_ = handle.mutex;
    owns_db_ = false;
    if (!init_schema_locked(err)) {
        db_ = nullptr;
        db_mutex_ = nullptr;
        return false;
    }
    return true;
}
void SqliteAgendaStore::close() {
    auto* mutex = db_mutex_;
    if (owns_db_ || !mutex) {
        std::lock_guard<std::mutex> lock(owned_mutex_);
        close_locked();
        return;
    }
    std::lock_guard<std::mutex> lock(*mutex);
    close_locked();
}

bool SqliteAgendaStore::is_open() const {
    return db_ != nullptr;
}
std::vector<GoalId> SqliteAgendaStore::load_goal_deps_locked(GoalId id) const {
    std::vector<GoalId> result;
    Stmt statement;
    if (sqlite3_prepare_v2(
            db_, "SELECT depends_on_goal_id FROM voluntas_goal_deps WHERE goal_id=? "
                 "ORDER BY depends_on_goal_id",
            -1, &statement.p, nullptr) != SQLITE_OK) return result;
    sqlite3_bind_int64(statement.p, 1, id);
    while (sqlite3_step(statement.p) == SQLITE_ROW)
        result.push_back(sqlite3_column_int64(statement.p, 0));
    return result;
}

std::vector<IntentionId> SqliteAgendaStore::load_intention_deps_locked(IntentionId id) const {
    std::vector<IntentionId> result;
    Stmt statement;
    if (sqlite3_prepare_v2(
            db_, "SELECT depends_on_intention_id FROM voluntas_intention_deps WHERE intention_id=? "
                 "ORDER BY depends_on_intention_id",
            -1, &statement.p, nullptr) != SQLITE_OK) return result;
    sqlite3_bind_int64(statement.p, 1, id);
    while (sqlite3_step(statement.p) == SQLITE_ROW)
        result.push_back(sqlite3_column_int64(statement.p, 0));
    return result;
}

bool SqliteAgendaStore::replace_goal_deps_locked(
    GoalId id, const std::vector<GoalId>& dependencies) {
    Stmt remove;
    if (sqlite3_prepare_v2(db_, "DELETE FROM voluntas_goal_deps WHERE goal_id=?", -1,
                           &remove.p, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(remove.p, 1, id);
    if (sqlite3_step(remove.p) != SQLITE_DONE) return false;

    Stmt insert;
    if (sqlite3_prepare_v2(
            db_, "INSERT OR IGNORE INTO voluntas_goal_deps(goal_id,depends_on_goal_id) VALUES(?,?)",
            -1, &insert.p, nullptr) != SQLITE_OK) return dependencies.empty();
    for (const auto dependency : dependencies) {
        if (dependency <= 0 || dependency == id) continue;
        sqlite3_reset(insert.p);
        sqlite3_clear_bindings(insert.p);
        sqlite3_bind_int64(insert.p, 1, id);
        sqlite3_bind_int64(insert.p, 2, dependency);
        if (sqlite3_step(insert.p) != SQLITE_DONE) return false;
    }
    return true;
}

bool SqliteAgendaStore::replace_intention_deps_locked(
    IntentionId id, const std::vector<IntentionId>& dependencies) {
    Stmt remove;
    if (sqlite3_prepare_v2(db_, "DELETE FROM voluntas_intention_deps WHERE intention_id=?", -1,
                           &remove.p, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(remove.p, 1, id);
    if (sqlite3_step(remove.p) != SQLITE_DONE) return false;

    Stmt insert;
    if (sqlite3_prepare_v2(
            db_, "INSERT OR IGNORE INTO voluntas_intention_deps(intention_id,depends_on_intention_id) "
                 "VALUES(?,?)",
            -1, &insert.p, nullptr) != SQLITE_OK) return dependencies.empty();
    for (const auto dependency : dependencies) {
        if (dependency <= 0 || dependency == id) continue;
        sqlite3_reset(insert.p);
        sqlite3_clear_bindings(insert.p);
        sqlite3_bind_int64(insert.p, 1, id);
        sqlite3_bind_int64(insert.p, 2, dependency);
        if (sqlite3_step(insert.p) != SQLITE_DONE) return false;
    }
    return true;
}
GoalId SqliteAgendaStore::create_goal(GoalRecord goal) {
    if (!db_ || !db_mutex_) return 0;
    std::lock_guard<std::mutex> lock(*db_mutex_);
    if (!exec_locked("SAVEPOINT create_goal")) return 0;
    const auto fail = [&]() {
        exec_locked("ROLLBACK TO create_goal; RELEASE create_goal");
        return GoalId{0};
    };

    const bool explicit_id = goal.goal_id > 0;
    const char* sql = explicit_id
        ? "INSERT INTO voluntas_goals(goal_id,parent_goal_id,session_id,topic_id,title,description,status,horizon,"
          "blocked_reason,paused,urgency,importance,created_at_ms,updated_at_ms) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)"
        : "INSERT INTO voluntas_goals(parent_goal_id,session_id,topic_id,title,description,status,horizon,"
          "blocked_reason,paused,urgency,importance,created_at_ms,updated_at_ms) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)";
    Stmt statement;
    if (sqlite3_prepare_v2(db_, sql, -1, &statement.p, nullptr) != SQLITE_OK) {
        last_error_ = sqlite3_errmsg(db_);
        return fail();
    }

    int index = 1;
    if (explicit_id) sqlite3_bind_int64(statement.p, index++, goal.goal_id);
    sqlite3_bind_int64(statement.p, index++, goal.parent_goal_id);
    bind_text(statement.p, index++, goal.session_id);
    bind_text(statement.p, index++, goal.topic_id);
    bind_text(statement.p, index++, goal.title);
    bind_text(statement.p, index++, goal.description);
    sqlite3_bind_int(statement.p, index++, static_cast<int>(goal.status));
    sqlite3_bind_int(statement.p, index++, static_cast<int>(goal.horizon));
    bind_text(statement.p, index++, goal.blocked_reason);
    sqlite3_bind_int(statement.p, index++, goal.paused);
    sqlite3_bind_double(statement.p, index++, goal.urgency);
    sqlite3_bind_double(statement.p, index++, goal.importance);
    sqlite3_bind_int64(statement.p, index++, goal.created_at_ms);
    sqlite3_bind_int64(statement.p, index++, goal.updated_at_ms);
    if (sqlite3_step(statement.p) != SQLITE_DONE) {
        last_error_ = sqlite3_errmsg(db_);
        return fail();
    }

    const GoalId id = explicit_id ? goal.goal_id : sqlite3_last_insert_rowid(db_);
    if (!replace_goal_deps_locked(id, goal.depends_on)) return fail();
    if (!exec_locked("RELEASE create_goal")) return 0;
    return id;
}

bool SqliteAgendaStore::update_goal(const GoalRecord& goal) {
    if (!db_ || !db_mutex_ || goal.goal_id <= 0) return false;
    std::lock_guard<std::mutex> lock(*db_mutex_);
    if (!exec_locked("SAVEPOINT update_goal")) return false;
    const auto fail = [&]() {
        exec_locked("ROLLBACK TO update_goal; RELEASE update_goal");
        return false;
    };

    Stmt statement;
    const char* sql =
        "UPDATE voluntas_goals SET parent_goal_id=?,session_id=?,topic_id=?,title=?,description=?,"
        "status=?,horizon=?,blocked_reason=?,paused=?,urgency=?,importance=?,created_at_ms=?,updated_at_ms=? "
        "WHERE goal_id=?";
    if (sqlite3_prepare_v2(db_, sql, -1, &statement.p, nullptr) != SQLITE_OK) return fail();
    sqlite3_bind_int64(statement.p, 1, goal.parent_goal_id);
    bind_text(statement.p, 2, goal.session_id);
    bind_text(statement.p, 3, goal.topic_id);
    bind_text(statement.p, 4, goal.title);
    bind_text(statement.p, 5, goal.description);
    sqlite3_bind_int(statement.p, 6, static_cast<int>(goal.status));
    sqlite3_bind_int(statement.p, 7, static_cast<int>(goal.horizon));
    bind_text(statement.p, 8, goal.blocked_reason);
    sqlite3_bind_int(statement.p, 9, goal.paused);
    sqlite3_bind_double(statement.p, 10, goal.urgency);
    sqlite3_bind_double(statement.p, 11, goal.importance);
    sqlite3_bind_int64(statement.p, 12, goal.created_at_ms);
    sqlite3_bind_int64(statement.p, 13, goal.updated_at_ms);
    sqlite3_bind_int64(statement.p, 14, goal.goal_id);
    if (sqlite3_step(statement.p) != SQLITE_DONE || sqlite3_changes(db_) == 0) return fail();
    if (!replace_goal_deps_locked(goal.goal_id, goal.depends_on)) return fail();
    return exec_locked("RELEASE update_goal");
}

std::optional<GoalRecord> SqliteAgendaStore::get_goal(GoalId id) const {
    if (!db_ || !db_mutex_ || id <= 0) return {};
    std::lock_guard<std::mutex> lock(*db_mutex_);
    Stmt statement;
    const char* sql =
        "SELECT goal_id,parent_goal_id,session_id,topic_id,title,description,status,horizon,"
        "blocked_reason,paused,urgency,importance,created_at_ms,updated_at_ms "
        "FROM voluntas_goals WHERE goal_id=?";
    if (sqlite3_prepare_v2(db_, sql, -1, &statement.p, nullptr) != SQLITE_OK) return {};
    sqlite3_bind_int64(statement.p, 1, id);
    if (sqlite3_step(statement.p) != SQLITE_ROW) return {};

    const int status = sqlite3_column_int(statement.p, 6);
    const int horizon = sqlite3_column_int(statement.p, 7);
    if (!valid_goal(status) || !valid_horizon(horizon)) return {};
    GoalRecord goal;
    goal.goal_id = sqlite3_column_int64(statement.p, 0);
    goal.parent_goal_id = sqlite3_column_int64(statement.p, 1);
    goal.session_id = text_col(statement.p, 2);
    goal.topic_id = text_col(statement.p, 3);
    goal.title = text_col(statement.p, 4);
    goal.description = text_col(statement.p, 5);
    goal.status = static_cast<GoalStatus>(status);
    goal.horizon = static_cast<GoalHorizon>(horizon);
    goal.blocked_reason = text_col(statement.p, 8);
    goal.paused = sqlite3_column_int(statement.p, 9) != 0;
    goal.urgency = static_cast<float>(sqlite3_column_double(statement.p, 10));
    goal.importance = static_cast<float>(sqlite3_column_double(statement.p, 11));
    goal.created_at_ms = sqlite3_column_int64(statement.p, 12);
    goal.updated_at_ms = sqlite3_column_int64(statement.p, 13);
    goal.depends_on = load_goal_deps_locked(goal.goal_id);
    return goal;
}

std::vector<GoalRecord> SqliteAgendaStore::list_goals(bool open_only, GoalId parent_id) const {
    std::vector<GoalRecord> result;
    if (!db_ || !db_mutex_) return result;
    std::lock_guard<std::mutex> lock(*db_mutex_);
    Stmt statement;
    const char* sql =
        "SELECT goal_id,parent_goal_id,session_id,topic_id,title,description,status,horizon,"
        "blocked_reason,paused,urgency,importance,created_at_ms,updated_at_ms FROM voluntas_goals "
        "WHERE (?=0 OR status IN (0,1,2,3)) AND (?<0 OR parent_goal_id=?) "
        "ORDER BY urgency DESC,goal_id ASC";
    if (sqlite3_prepare_v2(db_, sql, -1, &statement.p, nullptr) != SQLITE_OK) return result;
    sqlite3_bind_int(statement.p, 1, open_only);
    sqlite3_bind_int64(statement.p, 2, parent_id);
    sqlite3_bind_int64(statement.p, 3, parent_id);
    while (sqlite3_step(statement.p) == SQLITE_ROW) {
        const int status = sqlite3_column_int(statement.p, 6);
        const int horizon = sqlite3_column_int(statement.p, 7);
        if (!valid_goal(status) || !valid_horizon(horizon)) continue;
        GoalRecord goal;
        goal.goal_id = sqlite3_column_int64(statement.p, 0);
        goal.parent_goal_id = sqlite3_column_int64(statement.p, 1);
        goal.session_id = text_col(statement.p, 2);
        goal.topic_id = text_col(statement.p, 3);
        goal.title = text_col(statement.p, 4);
        goal.description = text_col(statement.p, 5);
        goal.status = static_cast<GoalStatus>(status);
        goal.horizon = static_cast<GoalHorizon>(horizon);
        goal.blocked_reason = text_col(statement.p, 8);
        goal.paused = sqlite3_column_int(statement.p, 9) != 0;
        goal.urgency = static_cast<float>(sqlite3_column_double(statement.p, 10));
        goal.importance = static_cast<float>(sqlite3_column_double(statement.p, 11));
        goal.created_at_ms = sqlite3_column_int64(statement.p, 12);
        goal.updated_at_ms = sqlite3_column_int64(statement.p, 13);
        goal.depends_on = load_goal_deps_locked(goal.goal_id);
        result.push_back(std::move(goal));
    }
    return result;
}
IntentionId SqliteAgendaStore::create_intention(AgendaItem a){if(!db_||!db_mutex_)return 0;std::lock_guard<std::mutex>l(*db_mutex_);if(!exec_locked("SAVEPOINT create_intention"))return 0;auto fail=[&](){exec_locked("ROLLBACK TO create_intention; RELEASE create_intention");return IntentionId{0};};bool explicit_id=a.intention_id>0;const char*sql=explicit_id?"INSERT INTO voluntas_intentions(intention_id,linked_goal_id,kind,status,horizon,session_id,topic_id,cue_text,batch_correlation_id,external_emitted_id,sequence_order,urgency,importance,social_expectation,defer_until_ms,created_at_ms,updated_at_ms,paused) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)":"INSERT INTO voluntas_intentions(linked_goal_id,kind,status,horizon,session_id,topic_id,cue_text,batch_correlation_id,external_emitted_id,sequence_order,urgency,importance,social_expectation,defer_until_ms,created_at_ms,updated_at_ms,paused) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)";Stmt s;if(sqlite3_prepare_v2(db_,sql,-1,&s.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}int i=1;if(explicit_id)sqlite3_bind_int64(s.p,i++,a.intention_id);sqlite3_bind_int64(s.p,i++,a.linked_goal_id);sqlite3_bind_int(s.p,i++,static_cast<int>(a.kind));sqlite3_bind_int(s.p,i++,static_cast<int>(a.status));sqlite3_bind_int(s.p,i++,static_cast<int>(a.horizon));bind_text(s.p,i++,a.session_id);bind_text(s.p,i++,a.topic_id);bind_text(s.p,i++,a.cue_text);bind_text(s.p,i++,a.batch_correlation_id);bind_text(s.p,i++,a.external_emitted_id);sqlite3_bind_int64(s.p,i++,static_cast<sqlite3_int64>(a.sequence_order));sqlite3_bind_double(s.p,i++,a.urgency);sqlite3_bind_double(s.p,i++,a.importance);sqlite3_bind_double(s.p,i++,a.social_expectation);sqlite3_bind_int64(s.p,i++,a.defer_until_ms);sqlite3_bind_int64(s.p,i++,a.created_at_ms);sqlite3_bind_int64(s.p,i++,a.updated_at_ms);sqlite3_bind_int(s.p,i++,a.paused);if(sqlite3_step(s.p)!=SQLITE_DONE){last_error_=sqlite3_errmsg(db_);return fail();}IntentionId id=explicit_id?a.intention_id:sqlite3_last_insert_rowid(db_);if(!replace_intention_deps_locked(id,a.depends_on))return fail();if(!exec_locked("RELEASE create_intention"))return 0;return id;}
bool SqliteAgendaStore::update_intention(const AgendaItem&a){if(!db_||!db_mutex_||a.intention_id<=0)return false;std::lock_guard<std::mutex>l(*db_mutex_);if(!exec_locked("SAVEPOINT update_intention"))return false;auto fail=[&](){exec_locked("ROLLBACK TO update_intention; RELEASE update_intention");return false;};Stmt s;const char*sql="UPDATE voluntas_intentions SET linked_goal_id=?,kind=?,status=?,horizon=?,session_id=?,topic_id=?,cue_text=?,batch_correlation_id=?,external_emitted_id=?,sequence_order=?,urgency=?,importance=?,social_expectation=?,defer_until_ms=?,created_at_ms=?,updated_at_ms=?,paused=? WHERE intention_id=?";if(sqlite3_prepare_v2(db_,sql,-1,&s.p,nullptr)!=SQLITE_OK)return fail();sqlite3_bind_int64(s.p,1,a.linked_goal_id);sqlite3_bind_int(s.p,2,static_cast<int>(a.kind));sqlite3_bind_int(s.p,3,static_cast<int>(a.status));sqlite3_bind_int(s.p,4,static_cast<int>(a.horizon));bind_text(s.p,5,a.session_id);bind_text(s.p,6,a.topic_id);bind_text(s.p,7,a.cue_text);bind_text(s.p,8,a.batch_correlation_id);bind_text(s.p,9,a.external_emitted_id);sqlite3_bind_int64(s.p,10,static_cast<sqlite3_int64>(a.sequence_order));sqlite3_bind_double(s.p,11,a.urgency);sqlite3_bind_double(s.p,12,a.importance);sqlite3_bind_double(s.p,13,a.social_expectation);sqlite3_bind_int64(s.p,14,a.defer_until_ms);sqlite3_bind_int64(s.p,15,a.created_at_ms);sqlite3_bind_int64(s.p,16,a.updated_at_ms);sqlite3_bind_int(s.p,17,a.paused);sqlite3_bind_int64(s.p,18,a.intention_id);if(sqlite3_step(s.p)!=SQLITE_DONE||sqlite3_changes(db_)==0)return fail();if(!replace_intention_deps_locked(a.intention_id,a.depends_on))return fail();return exec_locked("RELEASE update_intention");}
std::optional<AgendaItem> SqliteAgendaStore::get_intention(IntentionId id)const{if(!db_||!db_mutex_||id<=0)return {};std::lock_guard<std::mutex>l(*db_mutex_);Stmt s;const char*sql="SELECT intention_id,linked_goal_id,kind,status,horizon,session_id,topic_id,cue_text,batch_correlation_id,external_emitted_id,sequence_order,urgency,importance,social_expectation,defer_until_ms,created_at_ms,updated_at_ms,paused FROM voluntas_intentions WHERE intention_id=?";if(sqlite3_prepare_v2(db_,sql,-1,&s.p,nullptr)!=SQLITE_OK)return {};sqlite3_bind_int64(s.p,1,id);if(sqlite3_step(s.p)!=SQLITE_ROW)return {};int k=sqlite3_column_int(s.p,2),st=sqlite3_column_int(s.p,3),hz=sqlite3_column_int(s.p,4);if(!valid_kind(k)||!valid_status(st)||!valid_horizon(hz))return {};AgendaItem a;a.intention_id=sqlite3_column_int64(s.p,0);a.linked_goal_id=sqlite3_column_int64(s.p,1);a.kind=static_cast<IntentionKind>(k);a.status=static_cast<IntentionStatus>(st);a.horizon=static_cast<GoalHorizon>(hz);a.session_id=text_col(s.p,5);a.topic_id=text_col(s.p,6);a.cue_text=text_col(s.p,7);a.batch_correlation_id=text_col(s.p,8);a.external_emitted_id=text_col(s.p,9);auto seq=sqlite3_column_int64(s.p,10);a.sequence_order=seq>0?static_cast<size_t>(seq):0;a.urgency=static_cast<float>(sqlite3_column_double(s.p,11));a.importance=static_cast<float>(sqlite3_column_double(s.p,12));a.social_expectation=static_cast<float>(sqlite3_column_double(s.p,13));a.defer_until_ms=sqlite3_column_int64(s.p,14);a.created_at_ms=sqlite3_column_int64(s.p,15);a.updated_at_ms=sqlite3_column_int64(s.p,16);a.paused=sqlite3_column_int(s.p,17)!=0;a.depends_on=load_intention_deps_locked(id);return a;}
std::vector<AgendaItem> SqliteAgendaStore::list_intentions(bool open)const{std::vector<AgendaItem>v;if(!db_||!db_mutex_)return v;std::lock_guard<std::mutex>l(*db_mutex_);Stmt s;const char*sql="SELECT intention_id,linked_goal_id,kind,status,horizon,session_id,topic_id,cue_text,batch_correlation_id,external_emitted_id,sequence_order,urgency,importance,social_expectation,defer_until_ms,created_at_ms,updated_at_ms,paused FROM voluntas_intentions WHERE (?=0 OR status IN (0,1,2)) ORDER BY urgency DESC,sequence_order,intention_id";if(sqlite3_prepare_v2(db_,sql,-1,&s.p,nullptr)!=SQLITE_OK)return v;sqlite3_bind_int(s.p,1,open);while(sqlite3_step(s.p)==SQLITE_ROW){int k=sqlite3_column_int(s.p,2),st=sqlite3_column_int(s.p,3),hz=sqlite3_column_int(s.p,4);if(!valid_kind(k)||!valid_status(st)||!valid_horizon(hz))continue;AgendaItem a;a.intention_id=sqlite3_column_int64(s.p,0);a.linked_goal_id=sqlite3_column_int64(s.p,1);a.kind=static_cast<IntentionKind>(k);a.status=static_cast<IntentionStatus>(st);a.horizon=static_cast<GoalHorizon>(hz);a.session_id=text_col(s.p,5);a.topic_id=text_col(s.p,6);a.cue_text=text_col(s.p,7);a.batch_correlation_id=text_col(s.p,8);a.external_emitted_id=text_col(s.p,9);auto seq=sqlite3_column_int64(s.p,10);a.sequence_order=seq>0?static_cast<size_t>(seq):0;a.urgency=static_cast<float>(sqlite3_column_double(s.p,11));a.importance=static_cast<float>(sqlite3_column_double(s.p,12));a.social_expectation=static_cast<float>(sqlite3_column_double(s.p,13));a.defer_until_ms=sqlite3_column_int64(s.p,14);a.created_at_ms=sqlite3_column_int64(s.p,15);a.updated_at_ms=sqlite3_column_int64(s.p,16);a.paused=sqlite3_column_int(s.p,17)!=0;a.depends_on=load_intention_deps_locked(a.intention_id);v.push_back(std::move(a));}return v;}
int64_t SqliteAgendaStore::add_revision(WorkRevision r){if(!db_||!db_mutex_)return 0;std::lock_guard<std::mutex>l(*db_mutex_);Stmt s;if(sqlite3_prepare_v2(db_,"INSERT INTO voluntas_revisions(goal_id,intention_id,session_id,note,created_at_ms) VALUES(?,?,?,?,?)",-1,&s.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return 0;}sqlite3_bind_int64(s.p,1,r.goal_id);sqlite3_bind_int64(s.p,2,r.intention_id);bind_text(s.p,3,r.session_id);bind_text(s.p,4,r.note);sqlite3_bind_int64(s.p,5,r.created_at_ms);if(sqlite3_step(s.p)!=SQLITE_DONE){last_error_=sqlite3_errmsg(db_);return 0;}return sqlite3_last_insert_rowid(db_);}
std::vector<WorkRevision> SqliteAgendaStore::list_revisions(GoalId id)const{std::vector<WorkRevision>v;if(!db_||!db_mutex_)return v;std::lock_guard<std::mutex>l(*db_mutex_);Stmt s;if(sqlite3_prepare_v2(db_,"SELECT revision_id,goal_id,intention_id,session_id,note,created_at_ms FROM voluntas_revisions WHERE (?<=0 OR goal_id=?) ORDER BY revision_id",-1,&s.p,nullptr)!=SQLITE_OK)return v;sqlite3_bind_int64(s.p,1,id);sqlite3_bind_int64(s.p,2,id);while(sqlite3_step(s.p)==SQLITE_ROW){WorkRevision r;r.revision_id=sqlite3_column_int64(s.p,0);r.goal_id=sqlite3_column_int64(s.p,1);r.intention_id=sqlite3_column_int64(s.p,2);r.session_id=text_col(s.p,3);r.note=text_col(s.p,4);r.created_at_ms=sqlite3_column_int64(s.p,5);v.push_back(std::move(r));}return v;}
PruneResult SqliteAgendaStore::prune_intentions(const PruneOptions&o){PruneResult result;if(!db_||!db_mutex_||!prune_precheck(o))return result;std::lock_guard<std::mutex>lock(*db_mutex_);if(!exec_locked("SAVEPOINT prune_intentions"))return result;auto fail=[&](){exec_locked("ROLLBACK TO prune_intentions; RELEASE prune_intentions");return PruneResult{};};std::unordered_set<IntentionId>referenced;if(o.keep_open_dependencies){Stmt refs;if(sqlite3_prepare_v2(db_,"SELECT d.depends_on_intention_id FROM voluntas_intention_deps d JOIN voluntas_intentions i ON i.intention_id=d.intention_id WHERE i.status IN (0,1,2)",-1,&refs.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}while(sqlite3_step(refs.p)==SQLITE_ROW)referenced.insert(sqlite3_column_int64(refs.p,0));}std::vector<PruneCandidate<IntentionId>>items;{Stmt s;if(sqlite3_prepare_v2(db_,"SELECT intention_id,status,created_at_ms,updated_at_ms FROM voluntas_intentions WHERE status IN (3,4)",-1,&s.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}while(sqlite3_step(s.p)==SQLITE_ROW){const int status=sqlite3_column_int(s.p,1);if(!valid_status(status)||!prunable(static_cast<IntentionStatus>(status),o))continue;const auto ts=effective_timestamp(sqlite3_column_int64(s.p,3),sqlite3_column_int64(s.p,2));if(age_eligible(ts,o))items.push_back({sqlite3_column_int64(s.p,0),ts});}}std::sort(items.begin(),items.end(),[](const auto&a,const auto&b){return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.id<b.id;});Stmt del,rev;if(sqlite3_prepare_v2(db_,"DELETE FROM voluntas_intentions WHERE intention_id=?",-1,&del.p,nullptr)!=SQLITE_OK||sqlite3_prepare_v2(db_,"DELETE FROM voluntas_revisions WHERE goal_id=0 AND intention_id=?",-1,&rev.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}for(const auto&item:items){if(o.max_items&&result.pruned_intentions>=o.max_items)break;if(o.keep_open_dependencies&&referenced.count(item.id)){++result.skipped_referenced;continue;}sqlite3_reset(del.p);sqlite3_clear_bindings(del.p);sqlite3_bind_int64(del.p,1,item.id);if(sqlite3_step(del.p)!=SQLITE_DONE){last_error_=sqlite3_errmsg(db_);return fail();}sqlite3_reset(rev.p);sqlite3_clear_bindings(rev.p);sqlite3_bind_int64(rev.p,1,item.id);if(sqlite3_step(rev.p)!=SQLITE_DONE){last_error_=sqlite3_errmsg(db_);return fail();}++result.pruned_intentions;}if(!exec_locked("RELEASE prune_intentions"))return PruneResult{};return result;}
PruneResult SqliteAgendaStore::prune_goals(const PruneOptions&o){PruneResult result;if(!db_||!db_mutex_||!prune_precheck(o))return result;std::lock_guard<std::mutex>lock(*db_mutex_);if(!exec_locked("SAVEPOINT prune_goals"))return result;auto fail=[&](){exec_locked("ROLLBACK TO prune_goals; RELEASE prune_goals");return PruneResult{};};std::unordered_set<GoalId>referenced;if(o.keep_open_dependencies){const char*queries[]={"SELECT parent_goal_id FROM voluntas_goals WHERE status IN (0,1,2,3) AND parent_goal_id>0","SELECT d.depends_on_goal_id FROM voluntas_goal_deps d JOIN voluntas_goals g ON g.goal_id=d.goal_id WHERE g.status IN (0,1,2,3)","SELECT linked_goal_id FROM voluntas_intentions WHERE status IN (0,1,2) AND linked_goal_id>0"};for(const auto*query:queries){Stmt s;if(sqlite3_prepare_v2(db_,query,-1,&s.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}while(sqlite3_step(s.p)==SQLITE_ROW)referenced.insert(sqlite3_column_int64(s.p,0));}}std::vector<PruneCandidate<GoalId>>items;{Stmt s;if(sqlite3_prepare_v2(db_,"SELECT goal_id,status,created_at_ms,updated_at_ms FROM voluntas_goals WHERE status IN (4,5)",-1,&s.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}while(sqlite3_step(s.p)==SQLITE_ROW){const int status=sqlite3_column_int(s.p,1);if(!valid_goal(status)||!prunable(static_cast<GoalStatus>(status),o))continue;const auto ts=effective_timestamp(sqlite3_column_int64(s.p,3),sqlite3_column_int64(s.p,2));if(age_eligible(ts,o))items.push_back({sqlite3_column_int64(s.p,0),ts});}}std::sort(items.begin(),items.end(),[](const auto&a,const auto&b){return a.timestamp!=b.timestamp?a.timestamp<b.timestamp:a.id<b.id;});Stmt del,rev;if(sqlite3_prepare_v2(db_,"DELETE FROM voluntas_goals WHERE goal_id=?",-1,&del.p,nullptr)!=SQLITE_OK||sqlite3_prepare_v2(db_,"DELETE FROM voluntas_revisions WHERE goal_id=?",-1,&rev.p,nullptr)!=SQLITE_OK){last_error_=sqlite3_errmsg(db_);return fail();}for(const auto&item:items){if(o.max_items&&result.pruned_goals>=o.max_items)break;if(o.keep_open_dependencies&&referenced.count(item.id)){++result.skipped_referenced;continue;}sqlite3_reset(del.p);sqlite3_clear_bindings(del.p);sqlite3_bind_int64(del.p,1,item.id);if(sqlite3_step(del.p)!=SQLITE_DONE){last_error_=sqlite3_errmsg(db_);return fail();}sqlite3_reset(rev.p);sqlite3_clear_bindings(rev.p);sqlite3_bind_int64(rev.p,1,item.id);if(sqlite3_step(rev.p)!=SQLITE_DONE){last_error_=sqlite3_errmsg(db_);return fail();}++result.pruned_goals;}if(!exec_locked("RELEASE prune_goals"))return PruneResult{};return result;}
void SqliteAgendaStore::clear(){if(!db_||!db_mutex_)return;std::lock_guard<std::mutex>l(*db_mutex_);if(!exec_locked("SAVEPOINT voluntas_clear"))return;if(!exec_locked("DELETE FROM voluntas_revisions; DELETE FROM voluntas_intentions; DELETE FROM voluntas_goals;")){exec_locked("ROLLBACK TO voluntas_clear; RELEASE voluntas_clear");return;}exec_locked("RELEASE voluntas_clear");}
}
```

## File: submodules/voluntas/primitives/agenda-store/tests/test_agenda_store.cpp
```cpp
#include "consilium/voluntas/agenda_store.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
using namespace simulacrum::consilium::voluntas;
namespace {
void require(bool x,const std::string&m){if(!x)throw std::runtime_error("TEST GAGAL: "+m);}
struct TempDir{std::filesystem::path path;TempDir(){path=std::filesystem::temp_directory_path()/("consilium-voluntas-store-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));std::filesystem::create_directories(path);}~TempDir(){std::error_code e;std::filesystem::remove_all(path,e);}};
void contract(IAgendaStore&s){require(s.is_open(),"store open");GoalRecord p;p.title="Parent";p.session_id="s1";p.topic_id="T-MEM";p.status=GoalStatus::WaitingChildren;p.urgency=.8f;auto pid=s.create_goal(p);require(pid>0,"create parent");GoalRecord c;c.parent_goal_id=pid;c.title="Child";c.status=GoalStatus::Blocked;c.blocked_reason="knowledge_gap";c.depends_on={pid};auto cid=s.create_goal(c);require(cid>0,"create child");auto cg=s.get_goal(cid);require(cg&&cg->parent_goal_id==pid&&cg->blocked_reason=="knowledge_gap"&&cg->depends_on==std::vector<GoalId>{pid},"goal fields/deps");cg->status=GoalStatus::Achieved;cg->blocked_reason.clear();require(s.update_goal(*cg),"update goal");require(s.list_goals(true,-1).size()==1,"open goal filter");require(s.list_goals(false,pid).size()==1,"parent filter");AgendaItem a;a.linked_goal_id=pid;a.kind=IntentionKind::AdvanceGoal;a.status=IntentionStatus::Active;a.cue_text="Step 1";a.urgency=.8f;auto id1=s.create_intention(a);AgendaItem b;b.linked_goal_id=pid;b.kind=IntentionKind::ReplyUser;b.status=IntentionStatus::Deferred;b.cue_text="Step 2";b.sequence_order=1;b.depends_on={id1};b.defer_until_ms=5000;b.urgency=.8f;auto id2=s.create_intention(b);auto bi=s.get_intention(id2);require(bi&&bi->depends_on==std::vector<IntentionId>{id1}&&bi->defer_until_ms==5000,"intention fields/deps");bi->status=IntentionStatus::Fulfilled;require(s.update_intention(*bi),"update intention");require(s.list_intentions(true).size()==1,"open intention filter");WorkRevision r;r.goal_id=pid;r.intention_id=id1;r.note="Tambah detail";r.created_at_ms=1234;require(s.add_revision(r)>0,"revision create");auto rs=s.list_revisions(pid);require(rs.size()==1&&rs[0].note==r.note,"revision read");}
void prune_contract(IAgendaStore&s){s.clear();GoalRecord parent;parent.title="closed parent";parent.status=GoalStatus::Achieved;parent.created_at_ms=100;parent.updated_at_ms=150;const auto parent_id=s.create_goal(parent);GoalRecord child;child.parent_goal_id=parent_id;child.title="open child";child.status=GoalStatus::InProgress;child.created_at_ms=200;child.updated_at_ms=200;const auto child_id=s.create_goal(child);GoalRecord old;old.title="old closed";old.status=GoalStatus::Cancelled;old.created_at_ms=50;old.updated_at_ms=100;const auto old_id=s.create_goal(old);GoalRecord recent;recent.title="recent closed";recent.status=GoalStatus::Achieved;recent.created_at_ms=900;recent.updated_at_ms=950;const auto recent_id=s.create_goal(recent);WorkRevision rev;rev.goal_id=old_id;rev.note="old revision";require(s.add_revision(rev)>0,"add goal revision");AgendaItem terminal;terminal.status=IntentionStatus::Fulfilled;terminal.created_at_ms=100;terminal.updated_at_ms=100;const auto dependency_id=s.create_intention(terminal);AgendaItem waiter;waiter.status=IntentionStatus::Pending;waiter.linked_goal_id=child_id;waiter.depends_on={dependency_id};waiter.created_at_ms=200;waiter.updated_at_ms=200;const auto waiter_id=s.create_intention(waiter);AgendaItem free;free.status=IntentionStatus::Fulfilled;free.created_at_ms=120;free.updated_at_ms=120;const auto free_id=s.create_intention(free);AgendaItem fresh;fresh.status=IntentionStatus::Cancelled;fresh.created_at_ms=900;fresh.updated_at_ms=960;const auto fresh_id=s.create_intention(fresh);WorkRevision ir;ir.intention_id=free_id;ir.note="intention revision";require(s.add_revision(ir)>0,"add intention revision");PruneOptions o;o.now_ms=1000;o.min_age_ms=200;auto pi=s.prune_intentions(o);require(pi.pruned_intentions==1&&pi.skipped_referenced==1,"prune referenced intention safely");require(!s.get_intention(free_id)&&s.get_intention(dependency_id)&&s.get_intention(fresh_id)&&s.get_intention(waiter_id),"intention pruning selection");auto remaining_revisions=s.list_revisions(0);require(std::none_of(remaining_revisions.begin(),remaining_revisions.end(),[&](const auto&r){return r.goal_id==0&&r.intention_id==free_id;}),"pruned intention revision cleanup");auto pg=s.prune_goals(o);require(pg.pruned_goals==1&&pg.skipped_referenced==1,"prune referenced goal safely");require(!s.get_goal(old_id)&&s.get_goal(parent_id)&&s.get_goal(recent_id),"goal pruning selection");require(s.list_revisions(old_id).empty(),"pruned goal revision cleanup");auto child_copy=*s.get_goal(child_id);child_copy.status=GoalStatus::Achieved;child_copy.updated_at_ms=1100;require(s.update_goal(child_copy),"close child");auto waiter_copy=*s.get_intention(waiter_id);waiter_copy.status=IntentionStatus::Fulfilled;waiter_copy.updated_at_ms=1100;require(s.update_intention(waiter_copy),"fulfill waiter");PruneOptions all;all.now_ms=2000;all.min_age_ms=500;all.max_items=2;pi=s.prune_intentions(all);require(pi.pruned_intentions==2&&pi.skipped_referenced==0,"max-items pruning order");require(!s.get_intention(dependency_id)&&!s.get_intention(fresh_id)&&s.get_intention(waiter_id),"oldest intentions removed first");pg=s.prune_goals(all);require(pg.pruned_goals==2&&pg.skipped_referenced==0,"parent becomes eligible after child closes");require(!s.get_goal(parent_id)&&!s.get_goal(recent_id),"oldest eligible goals removed");}
void test_legacy_horizon_migration(){TempDir dir;const auto path=(dir.path/"legacy.sqlite").string();sqlite3* raw=nullptr;require(sqlite3_open(path.c_str(),&raw)==SQLITE_OK,"open legacy db");const char* sql="CREATE TABLE voluntas_goals(goal_id INTEGER PRIMARY KEY AUTOINCREMENT,parent_goal_id INTEGER NOT NULL DEFAULT 0,session_id TEXT NOT NULL,topic_id TEXT NOT NULL DEFAULT '',title TEXT NOT NULL,description TEXT NOT NULL DEFAULT '',status INTEGER NOT NULL,blocked_reason TEXT NOT NULL DEFAULT '',paused INTEGER NOT NULL DEFAULT 0,urgency REAL NOT NULL,importance REAL NOT NULL,created_at_ms INTEGER NOT NULL,updated_at_ms INTEGER NOT NULL);CREATE TABLE voluntas_intentions(intention_id INTEGER PRIMARY KEY AUTOINCREMENT,linked_goal_id INTEGER NOT NULL DEFAULT 0,kind INTEGER NOT NULL,status INTEGER NOT NULL,session_id TEXT NOT NULL,topic_id TEXT NOT NULL DEFAULT '',cue_text TEXT NOT NULL DEFAULT '',batch_correlation_id TEXT NOT NULL DEFAULT '',external_emitted_id TEXT NOT NULL DEFAULT '',sequence_order INTEGER NOT NULL DEFAULT 0,urgency REAL NOT NULL,importance REAL NOT NULL,social_expectation REAL NOT NULL,defer_until_ms INTEGER NOT NULL DEFAULT 0,created_at_ms INTEGER NOT NULL,updated_at_ms INTEGER NOT NULL,paused INTEGER NOT NULL DEFAULT 0);INSERT INTO voluntas_goals(session_id,title,status,urgency,importance,created_at_ms,updated_at_ms) VALUES('s','legacy',1,.5,.5,1,1);";require(sqlite3_exec(raw,sql,nullptr,nullptr,nullptr)==SQLITE_OK,"create legacy schema");sqlite3_close(raw);SqliteAgendaStore db;std::string error;require(db.open(path,&error),"migrate legacy schema: "+error);auto old=db.get_goal(1);require(old&&old->horizon==GoalHorizon::Session,"legacy row defaults to session");GoalRecord goal;goal.title="persistent";goal.horizon=GoalHorizon::Persistent;const auto gid=db.create_goal(goal);AgendaItem item;item.horizon=GoalHorizon::Persistent;const auto iid=db.create_intention(item);require(db.get_goal(gid)->horizon==GoalHorizon::Persistent,"persist goal horizon");require(db.get_intention(iid)->horizon==GoalHorizon::Persistent,"persist intention horizon");}
void test_stores(){InMemoryAgendaStore mem;contract(mem);prune_contract(mem);mem.clear();require(mem.list_goals(false,-1).empty()&&mem.list_intentions(false).empty(),"memory clear");TempDir dir;auto path=(dir.path/"agenda.sqlite").string();GoalId gid=0;IntentionId iid=0;{SqliteAgendaStore db;std::string err;require(db.open(path,&err),"sqlite open: "+err);contract(db);auto roots=db.list_goals(false,0);require(roots.size()==1,"root persisted");gid=roots[0].goal_id;auto items=db.list_intentions(false);require(items.size()==2,"intentions persisted");iid=items[1].intention_id;}{SqliteAgendaStore db;require(db.open(path),"sqlite reopen");require(db.get_goal(gid).has_value(),"goal after reopen");auto item=db.get_intention(iid);require(item&&item->depends_on.size()==1,"intention deps after reopen");require(db.list_revisions(gid).size()==1,"revision after reopen");prune_contract(db);db.clear();require(db.list_goals(false,-1).empty(),"sqlite clear");}}
void test_memory_and_borrowed(){SqliteAgendaStore memory;require(memory.open(":memory:"),"sqlite memory open");GoalRecord g;g.title="memory";require(memory.create_goal(g)>0,"sqlite memory write");memory.close();sqlite3*raw=nullptr;require(sqlite3_open(":memory:",&raw)==SQLITE_OK,"raw sqlite open");require(sqlite3_exec(raw,"CREATE TABLE host_data(x INT); INSERT INTO host_data VALUES(99);",nullptr,nullptr,nullptr)==SQLITE_OK,"seed host data");std::mutex mutex;{SqliteAgendaStore borrowed;require(borrowed.attach({raw,&mutex}),"borrow handle attach");GoalRecord bg;bg.title="borrowed";require(borrowed.create_goal(bg)>0,"borrowed write");borrowed.close();}sqlite3_stmt*st=nullptr;require(sqlite3_prepare_v2(raw,"SELECT x FROM host_data",-1,&st,nullptr)==SQLITE_OK,"borrow still open");require(sqlite3_step(st)==SQLITE_ROW&&sqlite3_column_int(st,0)==99,"host db intact");sqlite3_finalize(st);require(sqlite3_close(raw)==SQLITE_OK,"caller closes borrowed db");}
}
int main(){const std::vector<std::pair<const char*,std::function<void()>>>tests={{"in-memory and sqlite CRUD/persistence/pruning",test_stores},{"sqlite :memory: and borrowed handle lifecycle",test_memory_and_borrowed},{"legacy sqlite horizon migration",test_legacy_horizon_migration}};int failed=0;for(const auto&t:tests){try{t.second();std::cout<<"[PASS] "<<t.first<<'\n';}catch(const std::exception&e){++failed;std::cout<<"[FAIL] "<<t.first<<": "<<e.what()<<'\n';}}std::cout<<(tests.size()-failed)<<" PASS, "<<failed<<" FAIL\n";return failed?1:0;}
```

## File: submodules/voluntas/primitives/agenda-store/CMakeLists.txt
```
add_library(consilium-voluntas-store STATIC src/agenda_store.cpp include/consilium/voluntas/agenda_store.hpp)
add_library(Simulacrum::Consilium::Voluntas::Store ALIAS consilium-voluntas-store)
target_include_directories(consilium-voluntas-store PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(consilium-voluntas-store PUBLIC Simulacrum::Consilium::Voluntas::Types PRIVATE SQLite::SQLite3)
target_compile_features(consilium-voluntas-store PUBLIC cxx_std_17)
set_target_properties(consilium-voluntas-store PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(consilium-voluntas-store PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_voluntas_store_tests tests/test_agenda_store.cpp)
    target_link_libraries(consilium_voluntas_store_tests PRIVATE Simulacrum::Consilium::Voluntas::Store SQLite::SQLite3)
    target_compile_features(consilium_voluntas_store_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_voluntas_store_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_voluntas_store_tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_voluntas_store_tests COMMAND consilium_voluntas_store_tests)
endif()
```

## File: submodules/voluntas/primitives/voluntas-types/include/consilium/voluntas/voluntas_types.hpp
```cpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>
namespace simulacrum::consilium::voluntas {
using GoalId=int64_t; using IntentionId=int64_t;
enum class IntentionKind:uint8_t{ReplyUser=0,AdvanceGoal,MaintainMemory};
enum class IntentionStatus:uint8_t{Pending=0,Active,Deferred,Fulfilled,Cancelled};
enum class GoalStatus:uint8_t{Pending=0,InProgress,WaitingChildren,Blocked,Achieved,Cancelled};
enum class GoalHorizon:uint8_t{Session=0,Persistent=1};
enum class ReplyDecisionKind:uint8_t{ReplyNow=0,DeferReply,NoReply};
enum class WorkDirective:uint8_t{None=0,Pause,Resume,Revise,Cancel};
enum class ProfileLayerMode:uint8_t{Override=0,Additive=1};
inline const char* intention_kind_name(IntentionKind k)noexcept{switch(k){case IntentionKind::ReplyUser:return "reply_user";case IntentionKind::AdvanceGoal:return "advance_goal";case IntentionKind::MaintainMemory:return "maintain_memory";}return "unknown";}
inline const char* intention_status_name(IntentionStatus s)noexcept{switch(s){case IntentionStatus::Pending:return "pending";case IntentionStatus::Active:return "active";case IntentionStatus::Deferred:return "deferred";case IntentionStatus::Fulfilled:return "fulfilled";case IntentionStatus::Cancelled:return "cancelled";}return "unknown";}
inline const char* goal_status_name(GoalStatus s)noexcept{switch(s){case GoalStatus::Pending:return "pending";case GoalStatus::InProgress:return "in_progress";case GoalStatus::WaitingChildren:return "waiting_children";case GoalStatus::Blocked:return "blocked";case GoalStatus::Achieved:return "achieved";case GoalStatus::Cancelled:return "cancelled";}return "unknown";}
inline const char* goal_horizon_name(GoalHorizon h)noexcept{switch(h){case GoalHorizon::Session:return "session";case GoalHorizon::Persistent:return "persistent";}return "session";}
inline const char* reply_decision_name(ReplyDecisionKind d)noexcept{switch(d){case ReplyDecisionKind::ReplyNow:return "reply_now";case ReplyDecisionKind::DeferReply:return "defer_reply";case ReplyDecisionKind::NoReply:return "no_reply";}return "unknown";}
inline const char* work_directive_name(WorkDirective w)noexcept{switch(w){case WorkDirective::None:return "none";case WorkDirective::Pause:return "pause";case WorkDirective::Resume:return "resume";case WorkDirective::Revise:return "revise";case WorkDirective::Cancel:return "cancel";}return "none";}
inline const char* profile_layer_mode_name(ProfileLayerMode m)noexcept{switch(m){case ProfileLayerMode::Override:return "override";case ProfileLayerMode::Additive:return "additive";}return "override";}
inline bool is_open_intention_status(IntentionStatus s)noexcept{return s==IntentionStatus::Pending||s==IntentionStatus::Active||s==IntentionStatus::Deferred;}
inline bool is_open_goal_status(GoalStatus s)noexcept{return s==GoalStatus::Pending||s==GoalStatus::InProgress||s==GoalStatus::WaitingChildren||s==GoalStatus::Blocked;}
struct GoalRecord{GoalId goal_id=0,parent_goal_id=0;std::string session_id="default",topic_id,title,description;GoalStatus status=GoalStatus::Pending;GoalHorizon horizon=GoalHorizon::Session;std::string blocked_reason;bool paused=false;float urgency=.5f,importance=.5f;std::vector<GoalId> depends_on;int64_t created_at_ms=0,updated_at_ms=0;};
struct AgendaItem{IntentionId intention_id=0;GoalId linked_goal_id=0;IntentionKind kind=IntentionKind::ReplyUser;IntentionStatus status=IntentionStatus::Pending;GoalHorizon horizon=GoalHorizon::Session;std::string session_id="default",topic_id,cue_text,batch_correlation_id,external_emitted_id;size_t sequence_order=0;std::vector<IntentionId> depends_on;float urgency=.5f,importance=.5f,social_expectation=.5f;int64_t defer_until_ms=0,created_at_ms=0,updated_at_ms=0;bool paused=false;};
struct WorkRevision{int64_t revision_id=0;GoalId goal_id=0;IntentionId intention_id=0;std::string session_id="default",note;int64_t created_at_ms=0;};
struct AgendaSnapshot{size_t active_intentions_count=0,deferred_intentions_count=0,open_goals_count=0,blocked_goals_count=0;bool has_active_goal=false;GoalId active_goal_id=0;std::string active_goal_title;bool reply_deferred=false,forced_by_timeout=false;int64_t next_wake_ms=0;};
struct SelectResult{bool has_selection=false;AgendaItem intention;bool forced_by_timeout=false;int64_t earliest_wake_ms=0;std::vector<IntentionId> cascade_cancelled_ids;};
struct DirectiveRequest{WorkDirective directive=WorkDirective::None;GoalId target_goal_id=0;std::string session_id="default",note;int64_t now_ms=0;};
struct DirectiveResult{bool accepted=false;WorkDirective applied_directive=WorkDirective::None;GoalId target_goal_id=0;std::string message;};
struct ReplyEvaluation{ReplyDecisionKind decision=ReplyDecisionKind::ReplyNow;int64_t max_defer_ms=0;std::string reason;};
struct PruneOptions{int64_t now_ms=0;int64_t min_age_ms=0;size_t max_items=0;bool include_fulfilled=true;bool include_cancelled=true;bool keep_open_dependencies=true;};
struct PruneResult{size_t pruned_intentions=0;size_t pruned_goals=0;size_t skipped_referenced=0;};
struct UrgencyWeights{std::optional<float> urgency_weight;float importance_weight=0.0f;float social_weight=0.0f;float aging_rate_per_hour=0.0f;std::optional<float> aging_cap;float persistent_goal_bias=0.0f;};
struct UrgencyNoiseConfig{float amplitude=0.0f;uint64_t seed=0;int64_t window_ms=60000;};
struct ReplyPolicyConfig{float reply_now_threshold=0.0f;float defer_threshold=0.0f;float active_goal_suppression=0.0f;int64_t default_defer_ms=5000;int64_t max_defer_ms=30000;};
struct UrgencyProfile{ProfileLayerMode mode=ProfileLayerMode::Override;float weight=1.0f;UrgencyWeights weights;std::map<IntentionKind,float> kind_bias;std::map<std::string,float> topic_bias;UrgencyNoiseConfig noise;std::optional<ReplyPolicyConfig> reply_policy;};
}
```

## File: submodules/voluntas/primitives/voluntas-types/tests/test_voluntas_types.cpp
```cpp
#include "consilium/voluntas/voluntas_types.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace simulacrum::consilium::voluntas;
int main(){if(std::string(goal_status_name(GoalStatus::WaitingChildren))!="waiting_children"||std::string(intention_status_name(IntentionStatus::Deferred))!="deferred"||std::string(goal_horizon_name(GoalHorizon::Persistent))!="persistent"||std::string(profile_layer_mode_name(ProfileLayerMode::Additive))!="additive"||!is_open_goal_status(GoalStatus::Blocked)||is_open_goal_status(GoalStatus::Achieved)||!is_open_intention_status(IntentionStatus::Deferred)||is_open_intention_status(IntentionStatus::Fulfilled))throw std::runtime_error("status helpers");GoalRecord g;g.goal_id=1;g.title="Sample";g.horizon=GoalHorizon::Persistent;g.depends_on={2,3};if(g.depends_on.size()!=2||g.horizon!=GoalHorizon::Persistent)throw std::runtime_error("goal dependencies and horizon");SelectResult s;if(s.has_selection||s.earliest_wake_ms!=0)throw std::runtime_error("select defaults");PruneOptions po;if(!po.include_fulfilled||!po.include_cancelled||!po.keep_open_dependencies||po.max_items!=0)throw std::runtime_error("prune option defaults");PruneResult pr;if(pr.pruned_intentions||pr.pruned_goals||pr.skipped_referenced)throw std::runtime_error("prune result defaults");UrgencyProfile up;if(up.mode!=ProfileLayerMode::Override||up.weights.urgency_weight.has_value()||up.weights.aging_cap.has_value()||up.noise.amplitude!=0.0f)throw std::runtime_error("urgency profile defaults");std::cout<<"[PASS] consilium_voluntas_types_tests\n";return 0;}
```

## File: submodules/voluntas/primitives/voluntas-types/CMakeLists.txt
```
add_library(consilium-voluntas-types INTERFACE)
add_library(Simulacrum::Consilium::Voluntas::Types ALIAS consilium-voluntas-types)
target_include_directories(consilium-voluntas-types INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(consilium-voluntas-types INTERFACE cxx_std_17)
if(CONSILIUM_BUILD_TESTS)
    add_executable(consilium_voluntas_types_tests tests/test_voluntas_types.cpp)
    target_link_libraries(consilium_voluntas_types_tests PRIVATE Simulacrum::Consilium::Voluntas::Types)
    target_compile_features(consilium_voluntas_types_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_voluntas_types_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_voluntas_types_tests PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_voluntas_types_tests COMMAND consilium_voluntas_types_tests)
endif()
```

## File: submodules/voluntas/CMakeLists.txt
```
if(NOT TARGET SQLite::SQLite3)
    find_package(SQLite3 QUIET)
    if(NOT TARGET SQLite::SQLite3)
        get_filename_component(_voluntas_repo_root
            "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
        set(_voluntas_sqlite_amalg "${_voluntas_repo_root}/third-party/sqlite-amalgamation")
        if(EXISTS "${_voluntas_sqlite_amalg}/sqlite3.c")
            enable_language(C)
            add_library(sqlite3-consilium-static STATIC "${_voluntas_sqlite_amalg}/sqlite3.c")
            target_include_directories(sqlite3-consilium-static PUBLIC "${_voluntas_sqlite_amalg}")
            set_target_properties(sqlite3-consilium-static PROPERTIES POSITION_INDEPENDENT_CODE ON)
            add_library(SQLite::SQLite3 ALIAS sqlite3-consilium-static)
        else()
            message(FATAL_ERROR "SQLite3 was not found and sqlite-amalgamation is unavailable")
        endif()
    endif()
endif()

add_subdirectory(primitives/voluntas-types)
add_subdirectory(primitives/agenda-store)
add_subdirectory(orchestration/voluntas-runtime)
```

## File: tests/calibrate_consilium_embedding.cpp
```cpp
#include "consilium/consilium.hpp"
#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace simulacrum::consilium;
namespace fs = std::filesystem;

namespace {

struct SingleSample { std::string text; std::string expected_intent; };
struct MultiSample { std::string text; std::vector<std::string> expected_intents; };
struct MatrixConfig {
    std::string name, example_prefix, query_prefix;
    bool centering = false;
    int mrl_dim = 0;
};
struct EvalMetrics {
    MatrixConfig cfg;
    bool ok = false;
    int tp_total = 0, tp_top1_correct = 0;
    float tp_min = 1.0f, tp_mean = 0.0f, fp_max = -1.0f;
    float separation = -2.0f, suggested_threshold = 0.35f;
    int multi_total = 0, multi_exact_hits = 0;
    double build_ms = 0.0, avg_query_ms = 0.0;
    std::vector<std::string> notes;
};

std::string find_embedding_source(int argc, char** argv) {
    if (argc > 1 && argv[1] && *argv[1] && fs::is_regular_file(argv[1])) return argv[1];
    for (const char* env : {"SIMULACRUM_CONSILIUM_EMB_CONFIG", "SIMULACRUM_CONSILIUM_EMB_MODEL",
                            "SIMULACRUM_LLAMA_EMB_MODEL"}) {
        if (const char* path = std::getenv(env); path && *path && fs::is_regular_file(path)) return path;
    }
    for (const auto& candidate : {
             "model/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
             "model/embeddinggemma-2-Q8_0/embeddinggemma-2-Q8_0.gguf",
             "/media/edelweiss/nvme/Documents/llm/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
             "/media/edelweiss/nvme/Documents/llm/Qwen3-Embedding-0.6B-Q8_0/Qwen3-Embedding-0.6B-Q8_0.gguf"}) {
        if (fs::is_regular_file(candidate)) return candidate;
    }
    return {};
}

std::string escape_json(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

std::string build_calibration_json(const MatrixConfig& cfg, float threshold) {
    std::ostringstream out;
    out << R"JSON({
      "version": 5,
      "phase_0_preprocess": {
        "clause_split": {"enabled":true,"delimiters":[";",".","?","!","\n",","],
          "connectors":["lalu","kemudian","dan","then"],"min_clause_chars":2,"max_clauses":6,"include_full_text":true},
        "multi_question": {"enabled":true,"question_markers":["apa","apakah","bagaimana","kenapa","siapa","what","how","why"],
          "split_conjunctions":["dan","atau","and"],"strip_leading_conjunctions":["lalu","kemudian","dan","atau","then","and"],"evaluate_per_unit":true}
      },
      "phase_1_classify": {
        "defaults":{"threshold":)JSON" << threshold << R"JSON(,"top_k":6},
        "calibration":{"centering":)JSON" << (cfg.centering ? "true" : "false")
        << R"JSON(,"example_prefix":")JSON" << escape_json(cfg.example_prefix)
        << R"JSON(","query_prefix":")JSON" << escape_json(cfg.query_prefix)
        << R"JSON(","mrl_dimension":)JSON" << cfg.mrl_dim << R"JSON(,"background_examples":[
          "hari ini cuaca cerah sekali","halo apa kabar teman","terima kasih banyak atas bantuannya",
          "selamat pagi semuanya","what is the weather like today","okay sounds good to me",
          "saya sedang duduk santai di rumah","tolong jelaskan hal umum secara singkat"]},
        "intents":[
          {"key":"intent.code_debug","role":"action","examples":["tolong debug bug di kode program","perbaiki compile error pada file cpp","kenapa fungsi ini crash dan gagal link","fix the bug in this source code"]},
          {"key":"intent.memory_recall","role":"domain","examples":["apa yang saya katakan sebelumnya","ulangi jawaban kamu tadi","ingat catatan percakapan kemarin","what did I say earlier in our chat"]},
          {"key":"intent.cmd_pause","role":"control","examples":["tunda pekerjaan itu dulu","hentikan sementara tugas yang berjalan","pause the active task for now"]},
          {"key":"intent.cmd_resume","role":"control","examples":["lanjutkan tugas yang tertunda tadi","teruskan pekerjaan sebelumnya sekarang","resume the paused task"]},
          {"key":"intent.cmd_cancel","role":"control","examples":["batalkan tugas ini sekarang","tidak jadi dikerjakan hapus rencana ini","cancel the current task"]},
          {"key":"intent.summarize","role":"reply","examples":["buat ringkasan singkat dari hasil tadi","jelaskan intinya secara ringkas","summarize the findings briefly"]}
        ]
      }
    })JSON";
    return out.str();
}

const std::vector<SingleSample>& single_dataset() {
    static const std::vector<SingleSample> data = {
        {"tolong perbaiki error kode cpp ini", "intent.code_debug"},
        {"ada bug di CMakeLists.txt saat build", "intent.code_debug"},
        {"check why this module fails to compile", "intent.code_debug"},
        {"apa yang saya katakan tadi?", "intent.memory_recall"},
        {"tampilkan pesan saya sebelumnya", "intent.memory_recall"},
        {"remind me what I asked earlier", "intent.memory_recall"},
        {"tunda laporan itu dulu ya", "intent.cmd_pause"},
        {"hold on and pause the background job", "intent.cmd_pause"},
        {"lanjutkan pekerjaan yang tadi ditunda", "intent.cmd_resume"},
        {"continue the paused work now", "intent.cmd_resume"},
        {"batalkan pekerjaan itu saja", "intent.cmd_cancel"},
        {"abort and cancel that task", "intent.cmd_cancel"},
        {"apa intinya dari pembahasan tadi?", "intent.summarize"},
        {"give me a short summary", "intent.summarize"},
        {"halo apa kabar hari ini?", ""},
        {"cuaca di luar sangat panas sekali", ""},
        {"terima kasih banyak ya", ""},
        {"oke baiklah kalau begitu", ""},
        {"good morning have a nice day", ""},
        {"saya suka minum kopi di pagi hari", ""},
        {"berapa hasil dua tambah dua?", ""},
        {"ceritakan lelucon singkat tentang kucing", ""}
    };
    return data;
}

const std::vector<MultiSample>& multi_dataset() {
    static const std::vector<MultiSample> data = {
        {"tolong perbaiki error kode cpp ini, lalu apa yang saya katakan tadi?", {"intent.code_debug", "intent.memory_recall"}},
        {"tunda laporan itu dulu, lalu cek bug di CMakeLists.txt", {"intent.cmd_pause", "intent.code_debug"}},
        {"lanjutkan tugas tadi dan buat ringkasan singkatnya", {"intent.cmd_resume", "intent.summarize"}},
        {"terima kasih banyak, lalu tolong debug file main.cpp", {"intent.code_debug"}}
    };
    return data;
}

EvalMetrics evaluate_config(const intentio::EmbeddingAdapter::Ptr& adapter, const MatrixConfig& cfg) {
    EvalMetrics metrics;
    metrics.cfg = cfg;
    if (cfg.mrl_dim > 0 && adapter->dimension() > 0 && cfg.mrl_dim > adapter->dimension()) {
        metrics.notes.emplace_back("skipped: mrl_dim > adapter dim");
        return metrics;
    }
    auto definitions = std::make_shared<intentio::IntentDefinitionSet>(
        intentio::parse_definitions(build_calibration_json(cfg, -1.0f)));
    intentio::IntentRecognizer recognizer(adapter, definitions);
    std::string error;
    const auto build_start = std::chrono::steady_clock::now();
    if (!recognizer.build_prototypes(&error)) {
        metrics.notes.push_back("build_prototypes failed: " + error);
        return metrics;
    }
    metrics.build_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - build_start).count();

    double positive_score_sum = 0.0;
    double query_ms_sum = 0.0;
    const auto& singles = single_dataset();
    for (const auto& sample : singles) {
        const bool positive = !sample.expected_intent.empty();
        if (positive) ++metrics.tp_total;
        intentio::IntentQuery query;
        query.text = sample.text;
        const auto result = recognizer.process(query);
        query_ms_sum += result.elapsed_ms;
        if (!result.ok() || result.matches.empty()) {
            metrics.notes.push_back("empty matches for: " + sample.text);
            if (positive) metrics.tp_min = -1.0f;
            continue;
        }
        const auto& top = result.matches.front();
        if (!positive) {
            metrics.fp_max = std::max(metrics.fp_max, top.score);
            continue;
        }
        if (top.key == sample.expected_intent) ++metrics.tp_top1_correct;
        float expected_score = -1.0f;
        for (const auto& candidate : result.matches) {
            if (candidate.key == sample.expected_intent) {
                expected_score = candidate.score;
                break;
            }
        }
        metrics.tp_min = std::min(metrics.tp_min, expected_score);
        positive_score_sum += expected_score;
        if (top.key != sample.expected_intent) {
            std::ostringstream note;
            note << "miss '" << sample.text << "': got " << top.key << '(' << std::fixed
                 << std::setprecision(3) << top.score << "), expected " << sample.expected_intent
                 << '(' << expected_score << ')';
            metrics.notes.push_back(note.str());
        }
    }
    metrics.tp_mean = metrics.tp_total > 0
        ? static_cast<float>(positive_score_sum / static_cast<double>(metrics.tp_total)) : 0.0f;
    metrics.avg_query_ms = singles.empty() ? 0.0 : query_ms_sum / static_cast<double>(singles.size());
    metrics.separation = metrics.tp_min - metrics.fp_max;
    metrics.suggested_threshold = metrics.separation > 0.0f
        ? 0.5f * (metrics.tp_min + metrics.fp_max) : std::max(0.10f, metrics.fp_max + 0.03f);

    auto threshold_defs = std::make_shared<intentio::IntentDefinitionSet>(
        intentio::parse_definitions(build_calibration_json(cfg, metrics.suggested_threshold)));
    intentio::IntentRecognizer threshold_recognizer(adapter, threshold_defs);
    if (!threshold_recognizer.build_prototypes(&error)) {
        metrics.notes.push_back("threshold prototype build failed: " + error);
        return metrics;
    }
    const auto& multis = multi_dataset();
    metrics.multi_total = static_cast<int>(multis.size());
    for (const auto& sample : multis) {
        intentio::IntentQuery query;
        query.text = sample.text;
        const auto result = threshold_recognizer.process(query);
        std::vector<std::string> predicted;
        for (const auto& clause : result.clause_results) {
            if (!clause.primary_intent.empty() &&
                std::find(predicted.begin(), predicted.end(), clause.primary_intent) == predicted.end()) {
                predicted.push_back(clause.primary_intent);
            }
        }
        if (predicted == sample.expected_intents) {
            ++metrics.multi_exact_hits;
        } else {
            std::ostringstream note;
            note << "multi mismatch on '" << sample.text << "' (got:";
            for (const auto& key : predicted) note << ' ' << key;
            note << ')';
            metrics.notes.push_back(note.str());
        }
    }
    metrics.ok = true;
    return metrics;
}

} // namespace

int main(int argc, char** argv) {
    const std::string source = find_embedding_source(argc, argv);
    if (source.empty()) {
        std::cerr << "Embedding model tidak ditemukan. Berikan path model/config atau set SIMULACRUM_CONSILIUM_EMB_MODEL.\n";
        return 2;
    }
    auto adapter = std::make_shared<runtime::MachinaEmbeddingAdapter>();
    if (!adapter->initialize(source)) {
        std::cerr << "Gagal menginisialisasi MachinaEmbeddingAdapter: " << source << '\n';
        return 1;
    }
    std::cout << "=== CONSILIUM EMBEDDING CALIBRATION PROBE ===\n"
              << "Model      : " << source << '\n'
              << "Dimension  : " << adapter->dimension() << '\n'
              << "Fingerprint: " << adapter->identity_fingerprint() << "\n\n";

    const std::vector<std::tuple<std::string, std::string, std::string>> prefixes = {
        {"plain", "", ""},
        {"sym_classification", "task: classification | query: {text}", "task: classification | query: {text}"},
        {"sym_similarity", "task: sentence similarity | query: {text}", "task: sentence similarity | query: {text}"},
        {"asym_title_cls", "title: none | text: {text}", "task: classification | query: {text}"}
    };
    const std::vector<bool> centerings = {false, true};
    const std::vector<int> dimensions = {0, 256, 128};
    // Prime Machina's embedding cache for every prompt before comparing latency.
    for (const auto& [name, example_prefix, query_prefix] : prefixes) {
        for (bool centering : centerings) {
            for (int dimension : dimensions) {
                if (dimension > 0 && dimension > adapter->dimension()) continue;
                (void)evaluate_config(adapter,
                    MatrixConfig{name, example_prefix, query_prefix, centering, dimension});
            }
        }
    }
    std::cout << "Latency below: warm-cache query latency after one matrix warm-up pass.\n\n";
    std::vector<EvalMetrics> results;
    for (const auto& [name, example_prefix, query_prefix] : prefixes) {
        for (bool centering : centerings) {
            for (int dimension : dimensions) {
                if (dimension > 0 && dimension > adapter->dimension()) continue;
                results.push_back(evaluate_config(adapter,
                    MatrixConfig{name, example_prefix, query_prefix, centering, dimension}));
            }
        }
    }

    std::cout << std::left << std::setw(23) << "Prefix" << std::setw(6) << "Ctr"
              << std::setw(7) << "MRL" << std::setw(9) << "Top1"
              << std::setw(9) << "TP_min" << std::setw(9) << "TP_avg"
              << std::setw(9) << "FP_max" << std::setw(9) << "Sep"
              << std::setw(9) << "Thr" << std::setw(9) << "Multi"
              << std::setw(9) << "ms/q" << std::setw(10) << "Build ms" << '\n'
              << std::string(117, '-') << '\n';
    const EvalMetrics* best = nullptr;
    auto rank = [](const EvalMetrics& item) {
        return static_cast<double>(item.tp_top1_correct) * 100.0 +
               static_cast<double>(item.multi_exact_hits) * 25.0 +
               static_cast<double>(item.separation) * 10.0;
    };
    for (const auto& item : results) {
        if (!item.ok) continue;
        std::cout << std::left << std::setw(23) << item.cfg.name
                  << std::setw(6) << (item.cfg.centering ? "on" : "off")
                  << std::setw(7) << (item.cfg.mrl_dim == 0 ? "full" : std::to_string(item.cfg.mrl_dim))
                  << std::setw(9) << (std::to_string(item.tp_top1_correct) + "/" + std::to_string(item.tp_total))
                  << std::fixed << std::setprecision(3)
                  << std::setw(9) << item.tp_min << std::setw(9) << item.tp_mean
                  << std::setw(9) << item.fp_max << std::setw(9) << item.separation
                  << std::setw(9) << item.suggested_threshold
                  << std::setw(9) << (std::to_string(item.multi_exact_hits) + "/" + std::to_string(item.multi_total))
                  << std::setprecision(1) << std::setw(9) << item.avg_query_ms
                  << std::setw(10) << item.build_ms << '\n';
        if (!best || rank(item) > rank(*best)) best = &item;
    }
    if (best) {
        std::cout << "\n=== BEST CANDIDATE SUMMARY ===\n"
                  << "Config: prefix=" << best->cfg.name
                  << ", centering=" << (best->cfg.centering ? "true" : "false")
                  << ", mrl=" << (best->cfg.mrl_dim == 0 ? "full" : std::to_string(best->cfg.mrl_dim))
                  << ", suggested_threshold=" << std::fixed << std::setprecision(3)
                  << best->suggested_threshold << ", build_ms=" << std::setprecision(1)
                  << best->build_ms << '\n';
        for (const auto& note : best->notes) std::cout << "  note: " << note << '\n';
    }
    adapter->shutdown();
    return best ? 0 : 1;
}
```

## File: tests/test_consilium_behavior.cpp
```cpp
#include "consilium/consilium.hpp"
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
using namespace simulacrum::consilium;
namespace {
void require(bool cond,const std::string&msg){if(!cond)throw std::runtime_error("TEST GAGAL: "+msg);}
class BehaviorMockAdapter:public intentio::EmbeddingAdapter{public:bool ready_flag=false;bool initialize(const std::string&)override{ready_flag=true;return true;}bool ready()const override{return ready_flag;}int dimension()const override{return 6;}std::string identity_fingerprint()const override{return "behavior-mock-v1";}std::vector<float> embed(const std::string&text)override{if(!ready_flag)return {};std::string t=text;for(char&c:t)if(c>='A'&&c<='Z')c=static_cast<char>(c+('a'-'A'));std::vector<float>v(6);if(t.find("tunda")!=std::string::npos)v[0]=1;if(t.find("revisi")!=std::string::npos||t.find("ubah")!=std::string::npos)v[1]=1;if(t.find("batal")!=std::string::npos)v[2]=1;if(t.find("debug")!=std::string::npos||t.find("main.cpp")!=std::string::npos)v[3]=1;if(t.find("kabari")!=std::string::npos||t.find("status")!=std::string::npos)v[4]=1;if(v[0]==0&&v[1]==0&&v[2]==0&&v[3]==0&&v[4]==0)v[5]=1;float norm=0;for(float x:v)norm+=x*x;norm=std::sqrt(norm);for(float&x:v)x/=norm;return v;}};
class SpyVoluntasEngine final:public voluntas::IVoluntasEngine{public:voluntas::VoluntasSkeleton inner;mutable int evaluate_calls=0;mutable float last_social=-1;voluntas::IntentionId register_intention(voluntas::AgendaItem a)override{return inner.register_intention(std::move(a));}bool update_status(voluntas::IntentionId i,voluntas::IntentionStatus s,int64_t n)override{return inner.update_status(i,s,n);}std::optional<voluntas::AgendaItem> get_intention(voluntas::IntentionId i)const override{return inner.get_intention(i);}std::vector<voluntas::AgendaItem> list_intentions(bool a)const override{return inner.list_intentions(a);}voluntas::DirectiveResult apply_directive(const voluntas::DirectiveRequest&r)override{return inner.apply_directive(r);}voluntas::ReplyEvaluation evaluate_reply(const std::string&s,float f,int64_t n)const override{++evaluate_calls;last_social=f;return inner.evaluate_reply(s,f,n);}voluntas::AgendaSnapshot snapshot(int64_t n)const override{return inner.snapshot(n);}void clear()override{inner.clear();}};
std::shared_ptr<intentio::IntentPipeline> make_pipe(const std::shared_ptr<BehaviorMockAdapter>&a){const char*cfg=R"({"version":5,"phase_0_preprocess":{"clause_split":{"enabled":true,"delimiters":[";",".","?","!","\n",","],"connectors":["lalu","dan"],"min_clause_chars":2,"max_clauses":6,"include_full_text":true},"multi_question":{"enabled":true,"strip_leading_conjunctions":["lalu","dan"],"evaluate_per_unit":true}},"phase_1_classify":{"defaults":{"threshold":0.55,"top_k":5},"calibration":{"centering":false},"intents":[{"key":"cmd.pause","role":"control","examples":["tunda tugas"]},{"key":"cmd.revise","role":"control","examples":["revisi ubah rencana"]},{"key":"cmd.cancel","role":"control","examples":["batalkan tugas"]},{"key":"domain.code","role":"domain","examples":["debug main.cpp"]},{"key":"reply.ask","role":"reply","examples":["kabari statusnya"]}]},"phase_3_triggers":{"derived":[{"key":"voluntas.timeout_due","conditions":[{"source":"state","key":"voluntas.forced_by_timeout","op":"eq","value":"true"}]},{"key":"voluntas.deferred_wait","conditions":[{"source":"state","key":"voluntas.reply_deferred","op":"eq","value":"true"},{"source":"state","key":"voluntas.forced_by_timeout","op":"ne","value":"true"}]}]}})";auto defs=intentio::parse_pipeline_definitions(cfg);auto p=std::make_shared<intentio::IntentPipeline>(a,std::move(defs));if(a&&a->ready())require(p->build_prototypes(),"build prototypes");return p;}
void test_multiturn(){auto a=std::make_shared<BehaviorMockAdapter>();a->initialize("");auto p=make_pipe(a);intentio::IntentionRule wait;wait.name="wait";wait.kind=intentio::EmittedKind::Maintenance;wait.title_template="waiting";wait.trigger.conditions={{"voluntas.deferred_wait",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(wait);intentio::IntentionRule due;due.name="due";due.kind=intentio::EmittedKind::Reply;due.social_expectation=.95f;due.trigger.conditions={{"voluntas.timeout_due",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(due);auto v=std::make_shared<SpyVoluntasEngine>();voluntas::AgendaItem item;item.kind=voluntas::IntentionKind::ReplyUser;item.status=voluntas::IntentionStatus::Deferred;item.session_id="s1";item.defer_until_ms=5000;v->register_intention(item);ConsiliumCoordinator c(p,v);TurnInput before{"s1","before",3000,{}};before.query.text="cuaca cerah";auto x=c.process_turn(before);require(x.dispatched_intentions.size()==1&&x.dispatched_intentions[0].emitted_kind==intentio::EmittedKind::Maintenance,"deferred projection");require(v->last_social==0,"no reply social=0");TurnInput duein{"s1","due",5000,{}};duein.query.text="cuaca cerah";auto y=c.process_turn(duein);require(y.dispatched_intentions.size()==1&&y.dispatched_intentions[0].emitted_kind==intentio::EmittedKind::Reply&&v->last_social==.95f,"timeout reply projection");}
void test_noise_keeps_chain(){auto a=std::make_shared<BehaviorMockAdapter>();a->initialize("");auto p=make_pipe(a);intentio::IntentionRule r;r.name="pause";r.scope=intentio::EmitScope::PerClause;r.trigger.conditions={{"cmd.pause",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(r);intentio::IntentionRule s;s.name="code";s.kind=intentio::EmittedKind::ActionRequest;s.scope=intentio::EmitScope::PerClause;s.target_template="read";s.depends_on_previous_clause=true;s.trigger.conditions={{"domain.code",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(s);intentio::IntentQuery q;q.text="Tunda tugas, lalu cuaca hari ini cerah sekali, dan debug main.cpp";auto o=p->process(q);require(o.emission.intentions.size()==2&&o.emission.intentions[1].depends_on==std::vector<std::string>{o.emission.intentions[0].emitted_id},"noise maintains sequence chain");}
void test_cross_scope_topological(){auto a=std::make_shared<BehaviorMockAdapter>();a->initialize("");auto p=make_pipe(a);intentio::IntentionRule child;child.name="clause";child.kind=intentio::EmittedKind::Goal;child.scope=intentio::EmitScope::PerClause;child.depends_on_rules={"global"};child.trigger.conditions={{"domain.code",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(child);intentio::IntentionRule root;root.name="global";root.kind=intentio::EmittedKind::Maintenance;root.scope=intentio::EmitScope::Global;root.trigger.conditions=child.trigger.conditions;p->emitter().register_rule(root);auto v=std::make_shared<voluntas::VoluntasSkeleton>();ConsiliumCoordinator c(p,v);TurnInput in{"s","cross",100,{}};in.query.text="debug main.cpp";auto o=c.process_turn(in);require(o.dispatched_intentions.size()==2,"both cross scope dispatch");require(o.dispatched_intentions[0].emitted_kind==intentio::EmittedKind::Maintenance&&o.dispatched_intentions[1].emitted_kind==intentio::EmittedKind::Goal,"prerequisite dispatch first");require(o.dispatched_intentions[1].depends_on==std::vector<voluntas::IntentionId>{o.dispatched_intentions[0].voluntas_id},"cross-scope ID linkage");}
void test_transitive_deny(){auto a=std::make_shared<BehaviorMockAdapter>();a->initialize("");auto p=make_pipe(a);intentio::IntentionRule root;root.name="root";root.kind=intentio::EmittedKind::ActionRequest;root.scope=intentio::EmitScope::PerClause;root.target_template="danger";root.policy_mode=intentio::RulePolicyMode::Deny;root.trigger.conditions={{"domain.code",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(root);intentio::IntentionRule child;child.name="child";child.kind=intentio::EmittedKind::Goal;child.scope=intentio::EmitScope::PerClause;child.depends_on_rules={"root"};child.trigger.conditions=root.trigger.conditions;p->emitter().register_rule(child);intentio::IntentionRule grand;grand.name="grand";grand.kind=intentio::EmittedKind::Reply;grand.scope=intentio::EmitScope::Global;grand.depends_on_rules={"child"};grand.trigger.conditions=root.trigger.conditions;p->emitter().register_rule(grand);intentio::IntentionRule independent;independent.name="independent";independent.kind=intentio::EmittedKind::Reply;independent.scope=intentio::EmitScope::Global;independent.trigger.conditions=root.trigger.conditions;p->emitter().register_rule(independent);ConsiliumCoordinator c(p,std::make_shared<voluntas::VoluntasSkeleton>());TurnInput in{"s","deny",200,{}};in.query.text="debug main.cpp";auto o=c.process_turn(in);require(o.denied_emissions.size()==3,"transitive deny count");require(o.denied_emissions[0].rule_name=="root"&&o.denied_emissions[1].reason=="prerequisite_denied"&&o.denied_emissions[2].reason=="prerequisite_denied","deny reasons");require(o.dispatched_intentions.size()==1&&o.dispatched_intentions[0].emitted_kind==intentio::EmittedKind::Reply,"independent path dispatches");}
void test_revise_cancel(){auto a=std::make_shared<BehaviorMockAdapter>();a->initialize("");auto p=make_pipe(a);intentio::IntentionRule rev;rev.name="rev";rev.kind=intentio::EmittedKind::Directive;rev.scope=intentio::EmitScope::PerClause;rev.directive_template="revise";rev.target_ref_template="{state.voluntas.active_goal_id|0}";rev.trigger.conditions={{"cmd.revise",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(rev);intentio::IntentionRule can;can.name="can";can.kind=intentio::EmittedKind::Directive;can.scope=intentio::EmitScope::PerClause;can.directive_template="cancel";can.target_ref_template="{state.voluntas.active_goal_id|0}";can.trigger.conditions={{"cmd.cancel",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(can);auto v=std::make_shared<voluntas::VoluntasSkeleton>();voluntas::AgendaItem g;g.kind=voluntas::IntentionKind::AdvanceGoal;g.status=voluntas::IntentionStatus::Active;g.linked_goal_id=99;g.session_id="s1";g.cue_text="draft";auto id=v->register_intention(g);ConsiliumCoordinator c(p,v);TurnInput r{"s1","rev",1000,{}};r.query.text="revisi ubah rencana dengan detail baru";auto x=c.process_turn(r);require(x.directive_results.size()==1&&x.directive_results[0].accepted&&v->get_intention(id)->cue_text==r.query.text,"revise behavior");TurnInput d{"s1","can",1100,{}};d.query.text="batalkan tugas ini";auto y=c.process_turn(d);require(y.directive_results.size()==1&&y.directive_results[0].accepted&&v->get_intention(id)->status==voluntas::IntentionStatus::Cancelled&&!y.voluntas_snapshot.has_active_goal,"cancel behavior");}
void test_not_ready_disabled(){auto a=std::make_shared<BehaviorMockAdapter>();auto p=make_pipe(a);intentio::IntentionRule r;r.name="timeout";r.kind=intentio::EmittedKind::Reply;r.scope=intentio::EmitScope::Global;r.trigger.conditions={{"voluntas.timeout_due",intentio::StateOp::Active,"",intentio::ConditionSource::Intent,.5f}};p->emitter().register_rule(r);auto v=std::make_shared<voluntas::VoluntasSkeleton>();voluntas::AgendaItem d;d.kind=voluntas::IntentionKind::ReplyUser;d.status=voluntas::IntentionStatus::Deferred;d.session_id="s1";d.defer_until_ms=1000;v->register_intention(d);ConsiliumCoordinator c(p,v);TurnInput in{"s1","nr",1500,{}};in.query.text="debug main.cpp";auto x=c.process_turn(in);require(x.intentio_result.intent.status==intentio::IntentStatus::NotReady&&x.dispatched_intentions.size()==1,"state path when embedding not ready");p->recognizer().set_enabled(false);auto y=c.process_turn(in);require(y.intentio_result.intent.status==intentio::IntentStatus::Disabled&&y.dispatched_intentions.empty(),"disabled recognizer suppresses state triggers");}
}
int main(){const std::vector<std::pair<const char*,std::function<void()>>> suite={{"multi-turn state projection and reply social",test_multiturn},{"noise clause sequence chain",test_noise_keeps_chain},{"cross-scope topological dispatch",test_cross_scope_topological},{"transitive deny propagation",test_transitive_deny},{"revise and cancel directives",test_revise_cancel},{"not-ready and disabled degradation",test_not_ready_disabled}};int fails=0;for(const auto&x:suite){try{x.second();std::cout<<"[PASS] "<<x.first<<'\n';}catch(const std::exception&e){++fails;std::cout<<"[FAIL] "<<x.first<<": "<<e.what()<<'\n';}}std::cout<<(suite.size()-fails)<<" PASS, "<<fails<<" FAIL\n";return fails?1:0;}
```

## File: tests/test_consilium_e2e_loop.cpp
```cpp
#include "consilium/consilium.hpp"

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace simulacrum::consilium;
namespace {
void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

class LoopMockAdapter final : public intentio::EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int dimension() const override { return 6; }
    std::string identity_fingerprint() const override { return "e2e-loop-mock-v1"; }
    std::vector<float> embed(const std::string& text) override {
        std::string lower = text;
        for (char& c : lower)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> values(6, 0.0f);
        if (lower.find("cek") != std::string::npos || lower.find("main.cpp") != std::string::npos) values[0] += 1.0f;
        if (lower.find("laporan") != std::string::npos || lower.find("ringkas") != std::string::npos) values[1] += 1.0f;
        if (lower.find("alpha") != std::string::npos) values[2] += 1.0f;
        if (lower.find("beta") != std::string::npos) values[3] += 1.0f;
        if (lower.find("tunda") != std::string::npos) values[4] += 1.0f;
        if (lower.find("lanjutkan") != std::string::npos) values[5] += 1.0f;
        float norm = 0.0f;
        for (const float value : values) norm += value * value;
        norm = std::sqrt(norm);
        if (norm > 1e-9f) for (float& value : values) value /= norm;
        return values;
    }
private:
    bool ready_ = false;
};

using SimpleActionFn = std::function<std::string(const intentio::EmittedIntention&)>;
struct ExternalExecutionRunner {
    std::unordered_map<std::string, SimpleActionFn> handlers;
    std::unordered_map<std::string, intentio::EmittedIntention> emitted_by_id;

    void index_batch(const TurnOutcome& outcome) {
        for (const auto& emitted : outcome.intentio_result.emission.intentions)
            emitted_by_id[emitted.emitted_id] = emitted;
    }
    bool step(voluntas::IVoluntasEngine& engine, int64_t now_ms,
              const std::string& session, std::vector<std::string>& log) {
        const auto selected = engine.select_next(now_ms, session);
        if (!selected.has_selection) return false;
        const auto& agenda = selected.intention;
        std::string output;
        const auto emitted_it = emitted_by_id.find(agenda.external_emitted_id);
        if (emitted_it != emitted_by_id.end()) {
            const auto& emitted = emitted_it->second;
            const std::string key = !emitted.target.empty() ? emitted.target : emitted.intent_key;
            const auto handler = handlers.find(key);
            output = handler == handlers.end() ? "run intent " + key : handler->second(emitted);
        } else {
            output = "run intent " + agenda.cue_text;
        }
        log.push_back(std::move(output));
        require(engine.update_status(agenda.intention_id, voluntas::IntentionStatus::Fulfilled, now_ms),
                "gagal menandai intention Fulfilled");
        return true;
    }
};

std::shared_ptr<intentio::IntentPipeline> build_test_pipeline(
        const std::shared_ptr<LoopMockAdapter>& adapter) {
    const char* config = R"JSON({
      "version": 5,
      "phase_0_preprocess": {
        "clause_split": {"enabled":true,"delimiters":[";",".","?","!","\n",","],
          "connectors":["lalu","dan"],"min_clause_chars":2,"max_clauses":6,"include_full_text":true},
        "multi_question":{"enabled":true,"strip_leading_conjunctions":["lalu","dan"],"evaluate_per_unit":true}
      },
      "phase_1_classify": {
        "defaults":{"threshold":0.6,"top_k":5},"calibration":{"centering":false},
        "intents":[
          {"key":"intent.inspect","role":"action","examples":["cek bug main.cpp"]},
          {"key":"intent.report","role":"reply","examples":["tulis laporan ringkas"]},
          {"key":"intent.alpha","role":"domain","examples":["kerjakan tugas alpha"]},
          {"key":"intent.beta","role":"domain","examples":["kerjakan tugas beta"]},
          {"key":"cmd.pause","role":"control","examples":["tunda tugas"]},
          {"key":"cmd.resume","role":"control","examples":["lanjutkan tugas"]}
        ]
      },
      "phase_5_emit": {
        "enabled":true,"default_action_policy":"auto",
        "rules":[
          {"name":"emit_pause","kind":"directive","scope":"per_clause","priority":100,
           "directive":"pause","target_ref":"{state.voluntas.active_goal_id|0}",
           "conditions":[{"source":"intent","key":"cmd.pause","op":"active"}]},
          {"name":"emit_resume","kind":"directive","scope":"per_clause","priority":100,
           "directive":"resume","target_ref":"{state.voluntas.active_goal_id|0}",
           "conditions":[{"source":"intent","key":"cmd.resume","op":"active"}]},
          {"name":"emit_inspect","kind":"action_request","scope":"per_clause","priority":90,
           "urgency":0.40,"target":"fn_inspect","title":"Inspeksi kode",
           "conditions":[{"source":"intent","key":"intent.inspect","op":"active"}]},
          {"name":"emit_report","kind":"reply","scope":"per_clause","priority":80,
           "urgency":0.95,"title":"Susun laporan","depends_on_previous_clause":true,
           "conditions":[{"source":"intent","key":"intent.report","op":"active"}]},
          {"name":"emit_alpha","kind":"goal","scope":"per_clause","priority":60,
           "urgency":0.50,"title":"Tugas Alpha",
           "conditions":[{"source":"intent","key":"intent.alpha","op":"active"}]},
          {"name":"emit_beta","kind":"goal","scope":"per_clause","priority":60,
           "urgency":0.90,"title":"Tugas Beta",
           "conditions":[{"source":"intent","key":"intent.beta","op":"active"}]}
        ]
      }
    })JSON";
    auto definitions = intentio::parse_pipeline_definitions(config);
    auto pipeline = std::make_shared<intentio::IntentPipeline>(adapter, std::move(definitions));
    require(pipeline->build_prototypes(), "build prototypes");
    return pipeline;
}

void test_detect_emit_schedule_and_execute() {
    auto adapter = std::make_shared<LoopMockAdapter>(); adapter->initialize("");
    auto pipeline = build_test_pipeline(adapter);
    auto voluntas = std::make_shared<voluntas::VoluntasEngine>();
    std::string error;
    require(voluntas->open_sqlite(":memory:", &error), "open sqlite :memory:: " + error);
    ConsiliumCoordinator coordinator(pipeline, voluntas);
    ExternalExecutionRunner runner;
    runner.handlers["fn_inspect"] = [](const intentio::EmittedIntention&) { return std::string("run intent inspect"); };
    runner.handlers["intent.report"] = [](const intentio::EmittedIntention&) { return std::string("run intent report"); };
    TurnInput turn{"s1", "turn-e2e-1", 1000, {}};
    turn.query.text = "cek bug main.cpp, lalu tulis laporan ringkas";
    const auto outcome = coordinator.process_turn(turn);
    require(outcome.dispatched_intentions.size() == 2, "2 intentions masuk agenda voluntas");
    require(outcome.intentio_result.emission.intentions.size() == 2, "emitter menghasilkan tepat 2 items");
    const auto& emitted = outcome.intentio_result.emission.intentions;
    require(emitted[0].urgency == .40f && emitted[1].urgency == .95f &&
            emitted[1].sequence_order > emitted[0].sequence_order &&
            !emitted[1].depends_on.empty(), "urgency, sequence_order dan depends_on dipertahankan");
    runner.index_batch(outcome);
    std::vector<std::string> log;
    require(runner.step(*voluntas, 1100, "s1", log), "eksekusi item 1");
    require(runner.step(*voluntas, 1200, "s1", log), "eksekusi item 2");
    require(!runner.step(*voluntas, 1300, "s1", log), "agenda kosong setelah Fulfilled");
    require(log == std::vector<std::string>{"run intent inspect", "run intent report"},
            "sequence dependency menjadwalkan inspect sebelum report");
}

void test_priority_and_timeout_interleave() {
    auto adapter = std::make_shared<LoopMockAdapter>(); adapter->initialize("");
    auto pipeline = build_test_pipeline(adapter);
    auto voluntas = std::make_shared<voluntas::VoluntasEngine>();
    ConsiliumCoordinator coordinator(pipeline, voluntas);
    ExternalExecutionRunner runner;
    runner.handlers["intent.alpha"] = [](const intentio::EmittedIntention&) { return std::string("run intent alpha"); };
    runner.handlers["intent.beta"] = [](const intentio::EmittedIntention&) { return std::string("run intent beta"); };
    TurnInput turn{"s1", "turn-e2e-2", 1000, {}};
    turn.query.text = "kerjakan tugas alpha, dan kerjakan tugas beta";
    const auto outcome = coordinator.process_turn(turn);
    require(outcome.dispatched_intentions.size() == 2, "alpha dan beta masuk agenda");
    runner.index_batch(outcome);
    voluntas::AgendaItem deferred;
    deferred.kind = voluntas::IntentionKind::ReplyUser;
    deferred.status = voluntas::IntentionStatus::Deferred;
    deferred.session_id = "s1"; deferred.cue_text = "reply_timeout";
    deferred.urgency = .10f; deferred.defer_until_ms = 5000;
    voluntas->register_intention(deferred);
    std::vector<std::string> log;
    require(runner.step(*voluntas, 1100, "s1", log), "step 1");
    require(runner.step(*voluntas, 5000, "s1", log), "step 2");
    require(runner.step(*voluntas, 5100, "s1", log), "step 3");
    require(!runner.step(*voluntas, 5200, "s1", log), "agenda selesai");
    require(log == std::vector<std::string>{"run intent beta", "run intent reply_timeout", "run intent alpha"},
            "prioritas beta, timeout reply, lalu alpha");
}

void test_pause_resume_gates_external_execution() {
    auto adapter = std::make_shared<LoopMockAdapter>(); adapter->initialize("");
    auto pipeline = build_test_pipeline(adapter);
    auto voluntas = std::make_shared<voluntas::VoluntasEngine>();
    ConsiliumCoordinator coordinator(pipeline, voluntas);
    voluntas::GoalRecord goal; goal.session_id = "s1"; goal.title = "Inspeksi modul";
    goal.status = voluntas::GoalStatus::InProgress; goal.urgency = .8f;
    const auto goal_id = voluntas->create_goal(goal);
    ExternalExecutionRunner runner;
    runner.handlers["fn_inspect"] = [](const intentio::EmittedIntention&) { return std::string("run intent inspect"); };
    TurnInput first{"s1", "turn-1", 1000, {}}; first.query.text = "cek bug main.cpp";
    const auto first_outcome = coordinator.process_turn(first);
    require(first_outcome.dispatched_intentions.size() == 1, "inspect masuk agenda");
    auto item = voluntas->get_intention(first_outcome.dispatched_intentions[0].voluntas_id);
    require(item.has_value(), "ambil item agenda");
    item->linked_goal_id = goal_id;
    require(voluntas->store().update_intention(*item), "tautkan intention ke goal");
    runner.index_batch(first_outcome);

    TurnInput pause{"s1", "turn-pause", 1100, {}}; pause.query.text = "tunda tugas";
    const auto pause_outcome = coordinator.process_turn(pause);
    require(pause_outcome.directive_results.size() == 1 && pause_outcome.directive_results[0].accepted,
            "pause diterapkan");
    std::vector<std::string> log;
    require(!runner.step(*voluntas, 1200, "s1", log) && log.empty(), "paused tidak mengeksekusi handler");

    TurnInput resume{"s1", "turn-resume", 1300, {}}; resume.query.text = "lanjutkan tugas";
    const auto resume_outcome = coordinator.process_turn(resume);
    require(resume_outcome.directive_results.size() == 1 && resume_outcome.directive_results[0].accepted,
            "resume diterapkan ke goal yang sama");
    require(runner.step(*voluntas, 1400, "s1", log), "handler berjalan setelah resume");
    require(log == std::vector<std::string>{"run intent inspect"}, "handler berjalan tepat sekali");
}
} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"E2E detect -> emit -> voluntas -> external execution", test_detect_emit_schedule_and_execute},
        {"E2E priority ordering + deferred timeout interleave", test_priority_and_timeout_interleave},
        {"E2E pause/resume gates external execution", test_pause_resume_gates_external_execution},
    };
    size_t failed = 0;
    std::cout << "=== CONSILIUM E2E EXECUTION LOOP TESTS ===\n";
    for (const auto& test : suite) {
        try { test.second(); std::cout << "[PASS] " << test.first << '\n'; }
        catch (const std::exception& error) {
            ++failed; std::cout << "[FAIL] " << test.first << "\n       -> " << error.what() << '\n';
        }
    }
    std::cout << "=== " << suite.size() - failed << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
```

## File: tests/test_consilium_facade.cpp
```cpp
#include "consilium/consilium.hpp"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
using namespace simulacrum::consilium;
namespace {void req(bool x,const char*m){if(!x)throw std::runtime_error(m);}class Mock final:public intentio::EmbeddingAdapter{public:bool initialize(const std::string&)override{return true;}bool ready()const override{return true;}int dimension()const override{return 3;}std::string identity_fingerprint()const override{return "facade-test";}std::vector<float> embed(const std::string&s)override{std::vector<float>v(3);if(s.find("pause")!=std::string::npos||s.find("tunda")!=std::string::npos)v[0]=1;else if(s.find("debug")!=std::string::npos||s.find("code")!=std::string::npos)v[1]=1;else v[2]=1;return v;}};}
int main(){try{const std::string doc=R"({"version":5,"phase_0_preprocess":{"clause_split":{"enabled":true,"delimiters":[",","?"],"connectors":["lalu","dan"]}},"phase_1_classify":{"defaults":{"threshold":0.4,"top_k":4},"calibration":{"centering":false},"intents":[{"key":"pause","examples":["pause task"]},{"key":"code","examples":["debug code"]},{"key":"reply","examples":["summary now"]}]},"phase_5_emit":{"aliases":{"goal":{"state_key":"voluntas.active_goal_id","default":"0"},"file":{"state_key":"code.file","default":"main.cpp"}},"rules":[{"name":"pause","kind":"directive","scope":"per_clause","directive":"pause","target_ref":"{goal}","conditions":[{"source":"intent","key":"pause","op":"active"},{"source":"state","key":"voluntas.has_active_goal","op":"eq","value":"true"}]},{"name":"read","kind":"action_request","scope":"per_clause","target":"fs_read","args":["{file}"],"policy_hint":"auto","conditions":[{"source":"intent","key":"code","op":"active"}]},{"name":"blocked","kind":"action_request","scope":"global","target":"shell_exec","policy_hint":"deny","conditions":[{"source":"intent","key":"code","op":"active"}]},{"name":"reply","kind":"reply","scope":"per_clause","depends_on_rules":["read"],"conditions":[{"source":"intent","key":"reply","op":"active"}]}]}})";auto adapter=std::make_shared<Mock>();auto defs=intentio::parse_pipeline_definitions(doc);auto pipe=std::make_shared<intentio::IntentPipeline>(adapter,std::move(defs));req(pipe->build_prototypes(),"prototype build");auto vol=std::make_shared<voluntas::VoluntasSkeleton>();voluntas::AgendaItem goal;goal.kind=voluntas::IntentionKind::AdvanceGoal;goal.status=voluntas::IntentionStatus::Active;goal.linked_goal_id=77;goal.session_id="s";auto existing=vol->register_intention(goal);ConsiliumCoordinator coord(pipe,vol);TurnInput turn;turn.session_id="s";turn.correlation_id="turn";turn.now_ms=100;turn.query.text="pause task, lalu debug code, dan summary now?";turn.query.state.set("code.file","engine.cpp");auto out=coord.process_turn(turn);req(out.intentio_result.ok(),"pipeline success");req(out.intentio_result.intent.state.get_bool("voluntas.has_active_goal"),"voluntas projection");req(out.directive_results.size()==1&&out.directive_results[0].accepted&&out.directive_results[0].target_goal_id==77,"directive dispatch");req(vol->get_intention(existing)->paused,"directive applied");req(out.denied_emissions.size()==1&&out.denied_emissions[0].rule_name=="blocked","deny blocks emission");req(out.dispatched_intentions.size()==2,"agenda registrations");auto&a=out.dispatched_intentions[0];auto&b=out.dispatched_intentions[1];req(a.emitted_kind==intentio::EmittedKind::ActionRequest&&a.sequence_order==1,"action sequence order");req(b.emitted_kind==intentio::EmittedKind::Reply&&b.depends_on==std::vector<voluntas::IntentionId>{a.voluntas_id},"dependency ID translation");req(out.reply_evaluation.decision==voluntas::ReplyDecisionKind::ReplyNow,"reply evaluation");std::cout<<"[PASS] consilium_facade_tests\n";}catch(const std::exception&e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}return 0;}
```

## File: tests/test_consilium_live_embedding.cpp
```cpp
#include "consilium/consilium.hpp"
#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium;
namespace fs = std::filesystem;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string find_model() {
    for (const char* key : {"SIMULACRUM_CONSILIUM_EMB_CONFIG", "SIMULACRUM_CONSILIUM_EMB_MODEL",
                            "SIMULACRUM_LLAMA_EMB_MODEL"}) {
        if (const char* value = std::getenv(key); value && *value && fs::is_regular_file(value)) return value;
    }
    for (const auto& path : {"model/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
                             "model/embeddinggemma-2-Q8_0/embeddinggemma-2-Q8_0.gguf",
                             "/media/edelweiss/nvme/Documents/llm/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf"}) {
        if (fs::is_regular_file(path)) return path;
    }
    return {};
}

bool contains_gemma(const std::string& text) {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("gemma") != std::string::npos;
}

void check_adapter_contract() {
    runtime::MachinaEmbeddingAdapter adapter;
    require(!adapter.ready() && adapter.dimension() == 0, "adapter initial state");
    require(adapter.identity_fingerprint().empty() && adapter.embed("text").empty(), "not-ready outputs");
    require(adapter.embed_batch({"a", "b"}).empty(), "not-ready batch returns empty");
    require(!adapter.initialize("/absent/consilium-model.gguf"), "missing model rejected");
    require(!adapter.ready(), "failed initialize remains not-ready");
}
}

int main() {
    try {
        check_adapter_contract();
        std::cout << "[PASS] MachinaEmbeddingAdapter contract validation\n";
        const std::string source = find_model();
        if (source.empty()) {
            std::cout << "SKIP: set SIMULACRUM_CONSILIUM_EMB_MODEL or SIMULACRUM_CONSILIUM_EMB_CONFIG\n";
            return 77;
        }

        const fs::path temp = fs::temp_directory_path() /
            ("consilium-live-embedding-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(temp);
        try {
            auto adapter = std::make_shared<runtime::MachinaEmbeddingAdapter>();
            require(adapter->initialize(source), "Machina embedding model initialization failed: " + source);
            require(adapter->ready() && adapter->dimension() > 0, "embedding model dimension");
            std::cout << "Model: " << source << " | dim=" << adapter->dimension() << "\n";

            const bool gemma = contains_gemma(source);
            const int mrl = adapter->dimension() >= 256 ? 256 : 0;
            const std::string example_prefix = gemma ? "title: none | text: {text}" : "";
            const std::string query_prefix = gemma ? "task: classification | query: {text}" : "";
            const std::string definitions = std::string(R"JSON({
              "version":5,
              "phase_1_classify":{"defaults":{"threshold":0.15,"top_k":3},
                "calibration":{"centering":true,"example_prefix":")JSON") + example_prefix +
                R"JSON(","query_prefix":")JSON" + query_prefix + R"JSON(","mrl_dimension":)JSON" +
                std::to_string(mrl) + R"JSON(,"background_examples":["hari ini cuaca cerah","what is the weather today"]},
                "intents":[
                  {"key":"intent.code_debug","role":"action","examples":["tolong debug bug di kode program","perbaiki compile error pada file cpp","fix the bug in this source code"]},
                  {"key":"intent.memory_recall","role":"domain","examples":["apa yang saya katakan sebelumnya","ulangi jawaban kamu tadi","what did I say earlier"]}]},
              "phase_5_emit":{"enabled":true,"default_action_policy":"auto","rules":[
                {"name":"emit_debug","kind":"action_request","scope":"per_clause","priority":90,"urgency":0.85,"target":"fn_debug_code","title":"Debug kode","conditions":[{"source":"intent","key":"intent.code_debug","op":"active"}]},
                {"name":"emit_recall","kind":"goal","scope":"per_clause","priority":80,"urgency":0.65,"title":"Recall percakapan","depends_on_previous_clause":true,"conditions":[{"source":"intent","key":"intent.memory_recall","op":"active"}]}]}
            })JSON";

            auto pipeline_defs = intentio::parse_pipeline_definitions(definitions);
            auto pipeline = std::make_shared<intentio::IntentPipeline>(adapter, pipeline_defs);
            std::string error;
            require(pipeline->build_prototypes(&error), "prototype build failed: " + error);
            const std::string cache_path = (temp / "prototypes.bin").string();
            require(pipeline->save_prototypes(cache_path), "prototype cache save failed");
            auto cached_pipeline = std::make_shared<intentio::IntentPipeline>(adapter, pipeline_defs);
            require(cached_pipeline->load_prototypes(cache_path), "prototype cache reload failed");

            auto voluntas = std::make_shared<voluntas::VoluntasEngine>();
            require(voluntas->open_sqlite((temp / "agenda.sqlite").string()), "Voluntas SQLite open failed");
            ConsiliumCoordinator coordinator(cached_pipeline, voluntas);
            TurnInput turn{"live-session", "live-turn-1", 1000, {}};
            turn.query.text = "tolong perbaiki error kode cpp ini, lalu apa yang saya katakan tadi?";
            auto outcome = coordinator.process_turn(turn);
            require(outcome.intentio_result.ok(), "Intentio processing failed");
            require(!outcome.dispatched_intentions.empty(), "no intention dispatched to Voluntas");
            auto selected = voluntas->select_next(1100, "live-session");
            require(selected.has_selection, "Voluntas did not select live intention");
            std::cout << "[PASS] Live GGUF embedding -> Intentio -> Voluntas (dispatched="
                      << outcome.dispatched_intentions.size() << ")\n";
            adapter->shutdown();
            fs::remove_all(temp);
            return 0;
        } catch (...) {
            std::error_code ignored;
            fs::remove_all(temp, ignored);
            throw;
        }
    } catch (const std::exception& error) {
        std::cerr << "LIVE EMBEDDING TEST FAILED: " << error.what() << '\n';
        return 1;
    }
}
```

## File: tests/test_intentio_isolation.cpp
```cpp
#include "consilium/intentio.hpp"
#include <iostream>
#include <memory>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
int main(){auto defs=std::make_shared<IntentDefinitionSet>(parse_definitions(R"({"version":5,"phase_3_triggers":{"derived":[{"key":"pressure","conditions":[{"key":"usage","op":"gt","value":85}]}]},"phase_4_enrich":{"by_intent":{"pressure":{"hint":"compact"}}}})"));IntentPipeline pipe(nullptr,defs);IntentionRule r;r.name="maintenance";r.kind=EmittedKind::Maintenance;r.title_template="Compact {state.hint|none}";r.trigger.conditions={{"pressure",StateOp::Active,"",ConditionSource::Intent,.5f}};pipe.emitter().register_rule(r);IntentQuery q;q.state.set("usage",95);auto out=pipe.process(q);if(!out.ok()||out.emission.intentions.size()!=1||out.emission.intentions[0].title!="Compact compact")throw std::runtime_error("Intentio isolation behavior failed");std::cout<<"[PASS] consilium_intentio_isolation_tests\n";}
```

## File: tests/test_voluntas_isolation.cpp
```cpp
#include "consilium/voluntas.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium::voluntas;

int main() {
    VoluntasSkeleton engine;

    GoalRecord persistent_goal;
    persistent_goal.session_id = "session-a";
    persistent_goal.topic_id = "T-GOAL";
    persistent_goal.title = "cross-session goal";
    persistent_goal.status = GoalStatus::InProgress;
    persistent_goal.horizon = GoalHorizon::Persistent;
    persistent_goal.importance = 0.9f;
    const auto goal_id = engine.create_goal(persistent_goal);

    AgendaItem persistent_step;
    persistent_step.linked_goal_id = goal_id;
    persistent_step.session_id = "session-a";
    persistent_step.topic_id = "T-GOAL";
    persistent_step.kind = IntentionKind::AdvanceGoal;
    persistent_step.status = IntentionStatus::Active;
    persistent_step.horizon = GoalHorizon::Persistent;
    persistent_step.cue_text = "isolated persistent step";
    persistent_step.importance = 0.9f;
    const auto persistent_id = engine.register_intention(persistent_step);

    AgendaItem session_step;
    session_step.session_id = "session-a";
    session_step.topic_id = "T-SESSION";
    session_step.kind = IntentionKind::AdvanceGoal;
    session_step.cue_text = "session-only step";
    session_step.urgency = 0.8f;
    const auto session_id = engine.register_intention(session_step);

    UrgencyProfile persona;
    persona.mode = ProfileLayerMode::Override;
    persona.weights.importance_weight = 0.5f;
    persona.noise.amplitude = 0.05f;
    persona.noise.seed = 11;
    persona.noise.window_ms = 1000;
    engine.set_urgency_profile_layer("persona", persona);

    UrgencyProfile emotion;
    emotion.mode = ProfileLayerMode::Additive;
    emotion.topic_bias["T-GOAL"] = 0.2f;
    engine.set_urgency_profile_layer("emotion", emotion);

    const auto effective = engine.effective_urgency_profile();
    if (effective.weights.urgency_weight.value_or(0.0f) != 1.0f ||
        effective.weights.importance_weight != 0.5f ||
        effective.topic_bias.at("T-GOAL") != 0.2f) {
        throw std::runtime_error("Voluntas profile layers failed");
    }

    const auto selected = engine.select_next(100, "session-b");
    if (goal_id <= 0 || persistent_id <= 0 || session_id <= 0 ||
        !selected.has_selection || selected.intention.intention_id != persistent_id ||
        !engine.snapshot(100).has_active_goal) {
        throw std::runtime_error("Voluntas persistent cross-session isolation failed");
    }

    std::cout << "[PASS] consilium_voluntas_isolation_tests\n";
    return 0;
}
```

## File: CMakeLists.txt
```
cmake_minimum_required(VERSION 3.16)

set(CONSILIUM_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CONSILIUM_STANDALONE ON)
endif()

get_filename_component(CONSILIUM_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

if(CONSILIUM_STANDALONE)
    project(SimulacrumConsilium LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(CONSILIUM_ENABLE_INTENTIO "Aktifkan submodule intentio" ON)
option(CONSILIUM_ENABLE_VOLUNTAS "Aktifkan submodule voluntas" ON)
option(CONSILIUM_BUILD_MACHINA_ADAPTER "Build adapter embedding opsional ke Simulacrum::Machina" OFF)
option(CONSILIUM_BUILD_TESTS "Build unit & facade test consilium" ON)

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
endif()
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_path(_consilium_nlohmann_include NAMES nlohmann/json.hpp
        PATHS "${CONSILIUM_ROOT_DIR}/third-party/nlohmann_json/include"
              "${CONSILIUM_ROOT_DIR}/third-party/json/include"
              "${CMAKE_CURRENT_SOURCE_DIR}/third-party/nlohmann_json/include")
    if(_consilium_nlohmann_include)
        add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
        set_target_properties(nlohmann_json::nlohmann_json PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${_consilium_nlohmann_include}")
    elseif(CONSILIUM_STANDALONE)
        include(FetchContent)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
            FetchContent_Declare(nlohmann_json
                URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
                DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        else()
            FetchContent_Declare(nlohmann_json
                URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        endif()
        FetchContent_MakeAvailable(nlohmann_json)
    else()
        message(FATAL_ERROR "consilium membutuhkan nlohmann_json::nlohmann_json dari parent project")
    endif()
endif()

if(CONSILIUM_BUILD_TESTS)
    enable_testing()
endif()

if(CONSILIUM_ENABLE_INTENTIO AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/intentio/CMakeLists.txt")
    add_subdirectory(submodules/intentio)
endif()
if(CONSILIUM_ENABLE_VOLUNTAS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/voluntas/CMakeLists.txt")
    add_subdirectory(submodules/voluntas)
endif()

set(_consilium_has_coordinator OFF)
if(CONSILIUM_ENABLE_INTENTIO AND CONSILIUM_ENABLE_VOLUNTAS AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/orchestration/consilium-coordinator/CMakeLists.txt")
    add_subdirectory(submodules/orchestration/consilium-coordinator)
    set(_consilium_has_coordinator ON)
endif()

set(_consilium_has_machina_adapter OFF)
if(CONSILIUM_BUILD_MACHINA_ADAPTER AND CONSILIUM_ENABLE_INTENTIO AND
   TARGET Simulacrum::Consilium::Intentio::Recognizer AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/submodules/orchestration/machina-adapter/CMakeLists.txt")
    if(NOT TARGET Simulacrum::Machina)
        if(CONSILIUM_STANDALONE AND NOT DEFINED MACHINA_ENABLE_LLAMA_CPP)
            set(MACHINA_ENABLE_LLAMA_CPP ON CACHE BOOL "Enable llama.cpp backend for Consilium embedding adapter" FORCE)
        endif()
        set(MACHINA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CONSILIUM_ROOT_DIR}/modules/machina" "${CMAKE_BINARY_DIR}/machina")
    endif()
    add_subdirectory(submodules/orchestration/machina-adapter)
    set(_consilium_has_machina_adapter ON)
endif()

add_library(consilium INTERFACE)
add_library(Simulacrum::Consilium ALIAS consilium)
add_library(Simulacrum::ConsiliumCore ALIAS consilium)
target_include_directories(consilium INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(consilium INTERFACE cxx_std_17)

if(CONSILIUM_ENABLE_INTENTIO AND TARGET Simulacrum::Consilium::Intentio)
    target_link_libraries(consilium INTERFACE Simulacrum::Consilium::Intentio)
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_INTENTIO=1)
else()
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_INTENTIO=0)
endif()
if(CONSILIUM_ENABLE_VOLUNTAS AND TARGET Simulacrum::Consilium::Voluntas)
    target_link_libraries(consilium INTERFACE Simulacrum::Consilium::Voluntas)
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_VOLUNTAS=1)
else()
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_VOLUNTAS=0)
endif()
if(_consilium_has_coordinator AND TARGET Simulacrum::Consilium::Coordinator)
    target_link_libraries(consilium INTERFACE Simulacrum::Consilium::Coordinator)
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_COORDINATOR=1)
else()
    target_compile_definitions(consilium INTERFACE CONSILIUM_HAS_COORDINATOR=0)
endif()

if(_consilium_has_machina_adapter AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/calibrate_consilium_embedding.cpp")
    add_executable(consilium_calibration_probe tests/calibrate_consilium_embedding.cpp)
    target_link_libraries(consilium_calibration_probe PRIVATE
        Simulacrum::Consilium Simulacrum::Consilium::MachinaAdapter)
    target_compile_features(consilium_calibration_probe PRIVATE cxx_std_17)
    set_target_properties(consilium_calibration_probe PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_calibration_probe PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_facade.cpp")
    add_executable(consilium_facade_tests tests/test_consilium_facade.cpp)
    target_link_libraries(consilium_facade_tests PRIVATE Simulacrum::Consilium)
    target_compile_features(consilium_facade_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_facade_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_facade_tests COMMAND consilium_facade_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND CONSILIUM_ENABLE_INTENTIO AND
   TARGET Simulacrum::Consilium::Intentio AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_intentio_isolation.cpp")
    add_executable(consilium_intentio_isolation_tests tests/test_intentio_isolation.cpp)
    target_include_directories(consilium_intentio_isolation_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(consilium_intentio_isolation_tests PRIVATE Simulacrum::Consilium::Intentio)
    target_compile_features(consilium_intentio_isolation_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_intentio_isolation_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_intentio_isolation_tests COMMAND consilium_intentio_isolation_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND CONSILIUM_ENABLE_VOLUNTAS AND
   TARGET Simulacrum::Consilium::Voluntas AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_voluntas_isolation.cpp")
    add_executable(consilium_voluntas_isolation_tests tests/test_voluntas_isolation.cpp)
    target_include_directories(consilium_voluntas_isolation_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(consilium_voluntas_isolation_tests PRIVATE Simulacrum::Consilium::Voluntas)
    target_compile_features(consilium_voluntas_isolation_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_voluntas_isolation_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME consilium_voluntas_isolation_tests COMMAND consilium_voluntas_isolation_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_behavior.cpp")
    add_executable(consilium_behavior_tests tests/test_consilium_behavior.cpp)
    target_link_libraries(consilium_behavior_tests PRIVATE Simulacrum::Consilium)
    target_compile_features(consilium_behavior_tests PRIVATE cxx_std_17)
    target_compile_options(consilium_behavior_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_behavior_tests COMMAND consilium_behavior_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_e2e_loop.cpp")
    add_executable(consilium_e2e_loop_tests tests/test_consilium_e2e_loop.cpp)
    target_link_libraries(consilium_e2e_loop_tests PRIVATE Simulacrum::Consilium)
    target_compile_features(consilium_e2e_loop_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_e2e_loop_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_e2e_loop_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_e2e_loop_tests COMMAND consilium_e2e_loop_tests)
endif()

if(CONSILIUM_BUILD_TESTS AND _consilium_has_coordinator AND _consilium_has_machina_adapter AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_consilium_live_embedding.cpp")
    add_executable(consilium_live_embedding_tests tests/test_consilium_live_embedding.cpp)
    target_link_libraries(consilium_live_embedding_tests PRIVATE
        Simulacrum::Consilium Simulacrum::Consilium::MachinaAdapter)
    target_compile_features(consilium_live_embedding_tests PRIVATE cxx_std_17)
    set_target_properties(consilium_live_embedding_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(consilium_live_embedding_tests PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-Wno-unused-parameter>)
    add_test(NAME consilium_live_embedding_tests COMMAND consilium_live_embedding_tests)
    set_tests_properties(consilium_live_embedding_tests PROPERTIES SKIP_RETURN_CODE 77)
endif()

message(STATUS "[consilium] Configured (standalone=${CONSILIUM_STANDALONE}, intentio=${CONSILIUM_ENABLE_INTENTIO}, voluntas=${CONSILIUM_ENABLE_VOLUNTAS}, coordinator=${_consilium_has_coordinator}, machina_adapter=${_consilium_has_machina_adapter})")
```
