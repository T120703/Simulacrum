# Contextus

Contextus manages context entries in memory and selects entries for a requested profile.
It has no dependency on a model, memory database, or agent runtime.

## Lifecycle

Use `upsert` to create or replace an entry by globally unique ID, `erase` to remove
one, and `prune` to remove expired entries. Expiry is inclusive of the supplied
time. `snapshot` returns copies of all stored entries, including expired entries
that have not been pruned. Storage is process-local. Callers own persistence,
clock units and synchronization.

## Profiles

A profile declares a token budget and ordered source rules. Each rule limits the
number of selected entries from its source. Unlisted sources are excluded.
Entries are sorted by descending priority and then ascending ID within a source.
Entries that exceed the remaining budget are skipped. Token costs are supplied by
the caller, including formatting overhead. Assembly returns structured entries,
leaving message formatting and trust boundaries to the caller.

Example

```cpp
using namespace simulacrum::contextus;
Contextus context;
context.upsert({"turn-1", "history", "Hello", 6, 1, {}});
Profile chat{"chat", 1024, {{"history", 12}, {"memory", 4}}};
auto result = context.assemble(chat, 0);
```

Profiles can be constructed independently for different use cases. An empty source
list selects nothing. Duplicate or empty source names and empty entry IDs or
sources are rejected with `std::invalid_argument`.

## Integration

Link `Simulacrum::Contextus` and include `contextus/contextus.hpp`.
For automatic phases link `Simulacrum::ContextusRuntime` and include
`contextus/runtime.hpp`. This target requires the Consilium Memoria adapter,
enabled by default in the root and standalone builds.

```cpp
Profile profile{"chat", 4096, {
    {"consilium", 1, IntentBinding{"chat", "chat.intent"}},
    {"memory", 4, std::nullopt, true}
}};
profile.memoria_storage_dir = "data/example";
profile.intent_phase = Phase::Both;
profile.memoria_phase = Phase::Input;
simulacrum::memoria::MemoriaConfig config;
config.schema_paths = {"config/example-schema.json"};
config.sector_namespaces["intent"] = "intentio";
Runtime runtime(profile, config);
auto turn = runtime.run_turn(context, now, input, generate);
```

Use your own schema and populated store. The profile directory overrides
config.storage_dir. The runtime owns one store per instance and reuses it across
turns. Supply optional IntentDefinitionSet and embedding adapter as the third
and fourth constructor arguments. With no definitions, configured packs use
one main hybrid gate. The runtime reads existing pack records without seeding
or replacing them. Template sector IDs must match the profile.

The generator takes the input string and input Assembly and returns the output
string. After it returns, Contextus queries with that output. Both phases use
the supplied logical time. Results are available in turn.input, turn.output and
turn.after_output. Exceptions propagate. A failed generator skips the output phase.
No history or memory records are appended automatically.

Accepted intent keys use an estimated token per four bytes rounded up. Recall
uses Memoria's rendered lines and token estimates. One shared recall rule is
supported per runtime profile. Configured intent sectors and sectors tagged
intentio are excluded from recall. With both services disabled no store opens.

## Shared storage and activation

```cpp
Profile chat{"chat", 4096, {
    {"history", 12},
    {"consilium", 1, IntentBinding{"chat", "chat_intent"}},
    {"memory", 4, std::nullopt, true}
}};
chat.memoria_storage_dir = "data/lam/memory";
chat.intent_enabled = true;
chat.intent_phase = Phase::Input;
chat.memoria_phase = Phase::AfterOutput;

auto input = context.assemble(chat, now, intent_provider);
// After generation, bind the output to the recall provider.
auto after = context.assemble_at(Phase::AfterOutput, chat, later, {}, memoria_provider);
```

Replace per-rule paths with one profile directory. MemoriaProvider receives that
directory. IntentProvider receives a resolved IntentSector with the path
`<directory>/shards/intent.sqlite`. Set the optional third IntentBinding field
to the sector ID assigned by the template schema if it differs from intent.
Contextus uses Memoria's filename sanitizer and does not read the schema or open DBs.

Both providers default to enabled on input. Set either or both phase fields to
`Phase::Both` to run the corresponding provider on input and after output.
Pass the active providers to each call. Calling `assemble_at` with `Phase::Both`
throws `std::invalid_argument` because each call handles one event.
Set `intent_enabled=false` or `memoria_enabled=false` to skip that provider
in all phases. Intent still uses the shared directory when recall is disabled.
Disabled, zero-limit and out-of-phase rules
do not invoke providers or fall back to stored entries. Stored rules participate
in both phases. Each assembly has its own budget and transient results.
With the low-level API the caller triggers each phase and binds the relevant text.
After-output assembly does not modify generated text or persist records.

## Live integration test

With the root build configured for llama.cpp, the Memoria Machina adapter and
the Consilium Memoria adapter, run from the repository root:

```sh
cmake --build build --target contextus-live-tests
export CONTEXTUS_EMBEDDING_CONFIG="$PWD/config/embedding.machina.json"
export CONTEXTUS_LLM_MODEL="/absolute/path/to/chat-model.gguf"
ctest --test-dir build -R '^contextus-live-tests$' -V
```

Without both variables CTest skips this test. It creates a temporary store,
indexes two project codes, reopens it through Contextus and asks the model
for one code. It checks the selected fact and intent on both sides of generation.
The test requires a chat model that can follow a short exact-answer instruction.

## Natural response benchmark

Use the live test environment variables above. Build target
`contextus-intent-benchmark` and run `build/modules/contextus/contextus-intent-benchmark`
from the repository root. The program prints the embedding dimension followed
by JSON lines. It does not assert the output format. Review each new response
before scoring it. Do not reuse labels after regenerating answers.

The recorded run in [intent_results.json](intent_results.json) used
EmbeddingGemma-2 Q8_0 (768 dimensions) and LFM2.5-1.2B-Instruct Q4_K_M
with greedy sampling, 512 context tokens and a 256 token generation cap.
Four topics have six Indonesian questions each. Eight labels share one pack
with two examples each. The generator sees the recalled note and question only.
Both phases use the same recognizer and select one intent.

Input labels were fixed before generation. Output labels were assigned manually
by the assistant from the generated text before reading predictions. Use the
primary communicative act in context, independent of factual correctness.
A repeated location question counts as ask_place (11). Nonanswers, denials of
knowledge and offers of unrelated help count as other (9, 12, 18, 19, 23).
This label is absent from the pack. Ambiguous multi-topic answers, apparent
truncation (10, 13, 19, 21) and single-reviewer judgments limit interpretation.

Exact matches total 17/24 on input and 11/24 on output, or 11/19 for outputs
within the eight labels. The small two-project sample measures this fixture only.

## Paired replay

Reuse the embedding configuration above. From the repository root run

```sh
results=$(mktemp -d)
dataset=modules/contextus/docs/intent_results.json
for mode in baseline input output contrast; do
    build/modules/contextus/contextus-intent-benchmark "$mode" "$dataset" > "$results/phase-$mode" || exit 1
done
python3 modules/contextus/tests/score_intent.py "$dataset" "$results"
```

The recorded [comparison](intent_comparison.csv) uses frozen LLM responses.
Baseline reproduced all 48 predictions. The phase experiment indexes only
ask labels for input and only give labels for output in separate runs.
It scored 24/24 and 16/24. This hard filter cannot recognize reversed roles.
The contrast experiment keeps all eight labels and rephrases the examples
as matched question/answer pairs at two examples per label. It scored
12/24 and 13/24 against baseline 17/24 and 11/24. Changes in vocabulary
and phrasing are inseparable from pairing in this small experiment.

## Soft phase bias and paired examples with phase filtering

The benchmark retains accepted candidates in baseline replay mode and adds
50,000 priority units (0.05 on the original score scale) to ask labels at input
and give labels after output. Ties retain the previous order. This test-only
reranking does not recover rejected candidates. The combo modes instead index
only phase-specific labels with the same paired examples as contrast mode.

The original 24 turns are unchanged. The additional dataset contains eight
distinct user updates. Cases 25–32 use the retrieved note and a system request
to ask for a specific detail. Cases 33–40 reuse the updates with a demonstration
and a topic hint for the generator, omitting the note. The recognizer sees only
the user update and generated text. Run the benchmark with reverse or guided
to generate new replies. Relabel new outputs before scoring.

Cases 41–48 are manually authored follow-up controls, never model outputs.
Repeated inputs count once. Labels reflect the observed communicative act,
including incorrect answers. Cases 25 and 29 are indirect questions about
providing information, 40 asks about timing. Generic or mixed responses with
no clear primary category are other (27, 30, 31, 32). These annotations are
subjective. Use the frozen responses for reproducible comparisons.

```sh
results=$(mktemp -d)
for dataset in intent_results intent_reverse; do
    for mode in baseline combo-input combo-output; do
        build/modules/contextus/contextus-intent-benchmark "$mode" \
            "modules/contextus/docs/$dataset.json" > "$results/$dataset-$mode" || exit 1
    done
done
python3 modules/contextus/tests/score_bias.py "$results"
```

The scores column contains accepted priorities before the bonus, in millionths.

## Adaptive phase bias replay

Run `python3 modules/contextus/tests/score_adaptive.py` to reproduce
[intent_adaptive.csv](intent_adaptive.csv) from the recorded candidate scores.
The script verifies all baseline and fixed 0.05 predictions before scoring.
Gap and bonus use millionths. The preferred role gets max(0, 0.05 - gap),
where gap is the difference between the two highest accepted scores.
With fewer than two candidates there is no bonus. Ties favor the original leader.

Across 32 inputs and 40 model outputs, adaptive scoring matched 46/72 labels,
fixed 0.05 matched 47/72 and fixed 0.02 matched 46/72. The eight scripted
controls are separate. A smaller fixed bonus can yield similar rankings.
This is an exploratory comparison on previously inspected examples.

## Indonesian linguistic bias replay

Run `python3 modules/contextus/tests/score_linguistic.py` to reproduce
[intent_linguistic.csv](intent_linguistic.csv). The script joins the frozen
candidate scores, prior reference predictions and original texts by case and
phase. It does not generate new responses or train on labels.

A final question mark, request opener or short interrogative ending favors
ask candidates. Otherwise a declarative marker favors give candidates.
These cues add 0.05 regardless of phase. Unmatched text uses the prior adaptive
margin rule. Only one of 80 rows used that fallback. The rule changes the
speech act preference, not the topic ranking within each act.

Of 32 distinct inputs, 31 matched. Of 40 actual responses, 21 matched.
All eight scripted controls matched separately. The three model follow-ups
(25, 29, 40) had no exact matches. These rules were developed after inspecting
this small dataset. Evaluate on unseen examples before adopting them.

## Two-stage replay

Run `python3 -B modules/contextus/tests/score_two_stage.py` from the repository
root to reproduce [intent_two_stage.csv](intent_two_stage.csv). Stage one takes
the ask/give preference of the previous Indonesian cue classifier as a decision,
using the phase for unmatched text. Stage two independently ranks each topic
by the mean of its accepted ask and give priorities. All 80 rows have four
complete pairs. The composed prediction is stored in two_stage. The focused
variant overrides the topic only when a final question has cues for exactly
one topic. It does not use the expected label or the generation prompt.

| Method | Input | Model output | Combined | Scripted controls |
|---|---:|---:|---:|---:|
| Linguistic bias | 31/32 | 21/40 | 52/72 | 8/8 |
| Two stages | 32/32 | 21/40 | 53/72 | 8/8 |
| Two stages with question cues | 32/32 | 23/40 | 55/72 | 8/8 |

For separate act and topic metrics, exclude nine outputs labeled other because
they lack component labels. Of the 63 remaining examples, the two stages
matched 60 acts and 55 topics. Question cues improved topic matches to 57.
Keep other in overall accuracy. This is a retrospective test using previously
seen texts and frozen scores, with three model follow-ups and no new training.
