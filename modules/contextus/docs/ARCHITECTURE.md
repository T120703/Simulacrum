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

The example uses the default native strategy. See [Discretio](intent-integration.md)
for the optional E25 pipeline, its dedicated sectors and session handling.
Both strategies expose accepted decisions in `turn.input_intents` and
`turn.output_intents` before the assembly budget is applied.

Use your own schema and populated store. The profile directory overrides
config.storage_dir. The runtime owns one store per instance and reuses it across
turns. Supply optional IntentDefinitionSet and embedding adapter as the third
and fourth constructor arguments. With no definitions, configured packs use
one main hybrid gate. The native strategy reads existing pack records without seeding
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

## Unknown and multi-topic replay

Run `python3 -B modules/contextus/tests/score_unknown_multi.py` to reproduce
[intent_unknown_multi.csv](intent_unknown_multi.csv). Metrics go to stderr.
The script verifies all 80 previous focused predictions. Eight scripted questions
are controls and excluded from the 72 main predictions.

Unknown maps to the existing other label. Reject if the best accepted priority
is below 650000 or an output contains a nonanswer or placeholder cue. The lowest
observed maximum was 710758. Only text cues fired (5 TP, 1 FP, 4 FN).
Case 4 contains a valid answer and a disclaimer that triggered rejection.

The topic extension collects lexical mentions across the utterance. If none
match, retain the prior topic. If the focused topic lacks support and there are
hits, rank only the hits by paired score. Rejection overrides primary intent
but preserves topic mentions. This predicts a set of topics and one primary
intent, without assigning a separate act to each topic.

[Output topic annotations](output_topics.csv) were manually assigned to the
40 frozen replies before running the new rules. Include substantive mentions
even in nonanswers or incorrect statements. Ignore incidental phrases such as
today when unrelated to scheduling. Inputs and scripted controls use the
original single topic. Annotations and rules share the same reviewer and seen
data. This measures retrospective fit, not held-out generalization.

| Variant | Input | Output | Total |
|---|---:|---:|---:|
| Focused | 32/32 | 23/40 | 55/72 |
| Unknown | 32/32 | 27/40 | 59/72 |
| Multiple topics | 32/32 | 24/40 | 56/72 |
| Combined | 32/32 | 28/40 | 60/72 |

Exact output topic sets improved from 19/40 to 34/40. Micro-F1 across output
topic mentions improved from 0.638 to 0.961. The single-topic comparator can
never exactly match the 19 multi-topic replies. Exact input sets fell from
32/32 to 31/32. The combined model retained 55/63 known primary intents,
losing case 4 and recovering case 35 relative to the focused baseline.

## Clause replay

Run `python3 -B modules/contextus/tests/score_clauses.py` to reproduce
[intent_clauses.csv](intent_clauses.csv). The trace records evidence spans.
[Manual annotations](output_acts.csv) list unique ask/give and topic pairs
per reply, irrespective of factual accuracy. Repeated questions answered by
the speaker are not fresh requests. Indirect requests count (31 and 39).
Generic offers and placeholders alone do not count. A primary other can still
contain informative clauses. Inputs and scripted controls reuse their labels.
These are utterance-level sets, not annotated boundaries or ordered acts.

The previous method is projected to pairs by applying its one act to each
predicted topic, or no pairs for other. The unsplit control applies the new
extraction rules to a whole text. The clause variant splits on sentence ends,
line breaks, selected contrastive conjunctions and punctuation before questions.
It reuses lexical topic and speech-act cues locally, skips nonanswer spans and
unions pairs. If none are found it falls back to the previous known intent.
Only a unique pair can replace a known primary. Rejection remains in force for
the primary. No clause embeddings are recomputed.

Across 40 model outputs the previous and unsplit methods both scored 23 exact
sets and micro-F1 0.7704. Splitting scored 26 and 0.8758 (67 TP, 13 FP, 6 FN).
Gains on 12, 23, 25, 32, 33 and losses on 5, 15 leave a net gain of three.
Among the six previously rejected replies exact sets rose from 1 to 4. Among
the remaining 34 both scored 22. Mixed acts were correctly detected on 25 and
33, missed on 31 and 39 and falsely detected on 4, 5, 15 and 20. Primary
accuracy remained 60/72. Eight separate scripted controls passed. This small
retrospective evaluation uses a single annotator and only four mixed replies.

## Live clause embeddings

With the benchmark target and CONTEXTUS_EMBEDDING_CONFIG configured above,
run from the repository root:

```sh
python3 -B modules/contextus/tests/score_embeddings.py prepare > /tmp/contextus-spans.jsonl
build/modules/contextus/contextus-intent-benchmark embed < /tmp/contextus-spans.jsonl > /tmp/contextus-scores.jsonl
python3 -B modules/contextus/tests/score_embeddings.py /tmp/contextus-scores.jsonl
```

Use [saved scores](clause_scores.jsonl) instead of the temporary score file to
reproduce [the paired results](intent_embeddings.csv) without loading the model.
Index 0 is the normalized whole utterance. Positive indices enumerate the
previous splitter's nonempty spans, including list fragments. Machina ran
EmbeddingGemma-2 Q8_0 with 768 dimensions on 80 utterances, 228 spans and
16 original example strings. Each score is maximum cosine similarity to the
two examples of a label. The LLM responses and annotations were frozen.

All spans were embedded before applying the previous gates. Eleven spans
matched nonanswer cues and 82 more lacked topic markers. The remaining 135
were eligible for classification. Rules reproduces the prior lexical method.
Whole and local compare ask versus give for each lexically detected topic
using utterance and span scores respectively. Hybrid adds 0.05 to the local
score for the rule-preferred act. Nearest selects one of eight labels from
each eligible span. All retain the previous fallback and primary policy.
The comparison tests cosine ranking, not a new production retrieval pipeline.

| Method | Primary input | Primary output | Exact output sets | Output pair micro-F1 |
|---|---:|---:|---:|---:|
| Rules | 32/32 | 28/40 | 26/40 | 0.8758 |
| Whole | 26/32 | 24/40 | 15/40 | 0.4054 |
| Local | 26/32 | 28/40 | 17/40 | 0.6154 |
| Hybrid | 32/32 | 28/40 | 25/40 | 0.8701 |
| Nearest | 25/32 | 26/40 | 11/40 | 0.5481 |

All methods matched eight separate controls. Local detected three of four
mixed outputs but flagged 17 additional outputs. Hybrid introduced a false
ask_code in case 21. The sample is too small for general claims about mixed acts.

## Conditional clause embedding

With the embedding configuration and benchmark binary above, run

```sh
python3 -B modules/contextus/tests/benchmark_conditional.py \
  build/modules/contextus/contextus-intent-benchmark > /tmp/conditional.csv
python3 -B modules/contextus/tests/report_conditional.py /tmp/conditional.csv
```

[Recorded timings](intent_conditional.csv) are one sequential pass per mode.
Each embedding mode starts a new process and warms the model and 16 references
before timing. Per-text wall time includes segmentation, gates, worker I/O,
cosine ranking and aggregation. It excludes loading, warm-up, the prior
utterance decision (replayed), generation and recall. Calls count requests to
the adapter, not hardware executions. Index numbers start at one within each text.
Compare timings as local observations, not service latency guarantees.

Rules uses the previous linguistic decision. Full encodes every span before
filtering. Eligible encodes only spans passing the same topic and nonanswer
gates. Hybrid uses eligible calls with the previous 0.05 linguistic bonus.
Conditional uses one embedding per eligible span with no act marker or with
both declarative and question cues. Cosine similarity selects ask/give inside
each detected topic for ambiguous spans. Other spans keep their linguistic act.
The prior primary decision is preserved for ambiguous sets and rejected texts.
The reporter separates exact primary matches from pair-level errors and mixed
act detections. Main excludes eight scripted controls. All includes them.

## Conditional disagreement resolution

Run the same warmed worker on both policies, alternating order across trials.
Set CONTEXTUS_EMBEDDING_CONFIG as above. From the repository root:

```sh
binary=build/modules/contextus/contextus-intent-benchmark
python3 -B modules/contextus/tests/benchmark_conditional.py "$binary" conditional resolved > trial1.csv
python3 -B modules/contextus/tests/benchmark_conditional.py "$binary" resolved conditional > trial2.csv
python3 -B modules/contextus/tests/benchmark_conditional.py "$binary" conditional resolved > trial3.csv
python3 -B modules/contextus/tests/report_resolution.py trial1.csv trial2.csv trial3.csv
```

The resolved mode uses the same ambiguous spans as conditional. Per topic, keep
the linguistic act unless the competing cosine score is at least 0.70 and
leads by at least 0.02. Cosine similarity is not a calibrated probability.
The thresholds were chosen before this comparison on previously seen data.
The reporter verifies identical calls, stable predictions and the previous
conditional baseline. It counts quality once and pools times across trials.

## Calibration replay

Run `python3 -B modules/contextus/tests/calibrate_resolution.py` to regenerate
[paired predictions](resolution/calibration.csv). Each threshold pair is stored
as integer hundredths, cosine minimum first and margin second. The script
replays saved clause scores and verifies the previous live resolved predictions.
The grid uses 60 through 90 and 1 through 15 inclusive, step one. Minimize
pair FP + FN after aggregation. Break ties by squared distance to (70,2),
then lexicographic order. A group with no evidence retains the default.
Independent group minimization is valid here because every disagreement
proposes ask, and topic errors add independently.

Each of 32 distinct input texts holds out all its rows together. Scripted
controls never contribute to tuning. Modes with suffix _fit instead reuse
all main labels and are descriptive only. On held-out rows all three policies
matched linguistic-only pair predictions. Main intent accuracy was 60/72.
Output pair counts were 67 TP, 13 FP, 6 FN versus 66/18/7 for fixed resolution.
Mixed recall fell from 4/4 to 2/4. The fold containing outputs 31 and 39
selected (70,7) globally instead of (78,2), losing both indirect requests.
Only 20 disagreements occurred (16 code, 2 lead, 1 place, 1 time), none
proposing give. Avoid inferring a stable advantage for finer-grained settings.
No inference or timing was repeated.

## Multi-objective calibration

Run `python3 -B modules/contextus/tests/calibrate_multi.py` to reproduce
[metrics](resolution/multi_metrics.csv) and [predictions](resolution/multi_objective.csv).
Use full_fit=False for grouped validation. Full fits only describe training data.
Each of the same 32 splits excludes one input with all associated replies.
The eight scripted controls never enter fitting. Within each training split
collapse grid settings with identical override decisions, retaining the nearest
to the default. Search the joint product across groups because mixed acts can
span topics. Require zero missed mixed replies in training, maximize pair
micro-F1 on all training texts and break ties by fewer pair FP, fewer mixed FP,
then distance to the fixed policy and numerical order.

All three strategies reproduce the earlier single-objective predictions on
all 80 rows. On 40 model replies, F1 is 0.8758 with 13 pair FP and mixed
recall 2/4. The fixed policy scores 0.8408 with 18 pair FP and mixed recall
4/4. Cases 31 and 39 share an input, leaving only two positive examples in
that training fold. Training recall does not guarantee held-out recall.
No new inference or latency measurement was performed.
