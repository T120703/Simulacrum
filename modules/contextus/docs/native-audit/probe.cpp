// Standalone contract checks against unmodified Consilium.
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include "consilium/intentio/recognizer/match_scoring.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;

void check(bool pass, const char* label) {
    if (!pass) throw std::runtime_error(label);
    std::cout << "PASS " << label << '\n';
}

int main() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"({
      "schema_version":1,
      "preprocess":{"split":{"enabled":true,"delimiters":[";","?"]}},
      "gates":[
        {"schema_version":1,"depth":0,"lane":0,"mode":"trigger_only","packs":["cue"]},
        {"schema_version":1,"depth":1,"lane":0,"mode":"trigger_only","packs":["reply"]},
        {"schema_version":1,"depth":2,"lane":0,"mode":"semantic","packs":["fallback"],
         "when":{"conditions":[{"source":"group","key":"reply","op":"not_active"}]}}
      ],
      "packs":[
        {"schema_version":1,"pack_id":"cue","cues":{"confirmation":"iya","correction":"ralat"}},
        {"schema_version":1,"pack_id":"reply","triggers":{"derived":[
          {"key":"give_place","when":{"conditions":[
            {"key":"pending","op":"eq","value":"place"},{"key":"confirmation","op":"exists"}]}},
          {"key":"give_code","when":{"conditions":[
            {"key":"focus","op":"eq","value":"code"},{"key":"correction","op":"exists"}]}}
        ]}},
        {"schema_version":1,"pack_id":"fallback"}
      ],
      "records":[{"key":"ask_time","pack_id":"fallback","examples":["kapan"]}]
    })"));
    // Controlled vectors test routing, not language accuracy.
    int calls = 0;
    auto adapter = std::make_shared<CallbackEmbeddingAdapter>(2,"routing",[&](const std::string& s) {
        ++calls;
        return s == "kapan" ? std::vector<float>{1,0} : std::vector<float>{0,1};
    });
    auto store = std::make_shared<InMemoryIntentRetriever>(adapter, defs->config);
    store->upsert_group(defs->packs.back(),defs->records);
    IntentRecognizer engine(store,defs);
    IntentQuery q;
    q.text = "iya";
    q.state.set("pending","place");
    calls = 0;
    auto a = engine.process(q);
    check(a.active_names == std::vector<std::string>{"give_place"} && calls == 0,
          "pending + cue derives intent and skips semantic gate");
    check(a.units.at(0).state.has("confirmation") && !a.state.has("confirmation"),
          "cue remains unit-local");
    q.state = {};
    auto b = engine.process(q);
    check(b.ok() && !b.has_active_intents() && calls > 0, "no automatic carry and no match");
    q.state.set("focus","code");
    q.text = "ralat; kapan?";
    auto c = engine.process(q);
    check(c.units.size()==2 && c.units[1].unit.text=="kapan" && !c.units[1].state.has("correction"),
          "split removes delimiter and isolates units");
    check(c.active_names == std::vector<std::string>{"ask_time","give_code"},
          "focus + correction and semantic fallback coexist");
    std::vector<IntentMatch> matches(3);
    matches[0].score=.78f; matches[1].score=.77f; matches[2].score=.72f;
    ScoringConfig cfg;
    cfg.threshold=.70f; cfg.min_margin=.02f; cfg.top_k=1;
    detail::finalize_matches(matches,cfg);
    check(matches.size()==3 && matches[0].accepted && !matches[1].accepted && matches[2].accepted,
          "native margin keeps winner and distant candidate despite top_k=1");
}
