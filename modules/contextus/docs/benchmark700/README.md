# Indonesian intent calibration benchmark

The fixture contains 700 unique utterances, 100 per category. The original
72 non-control utterances are fold 0, including 40 saved LFM2.5 outputs.
Folds 1–5 contain 628 synthetic fixtures authored with templates, including
assistant-role responses. These are not new local model generations. Cases
sharing new sentence families and project names stay in the same fold.
The five project names within a family are substitutions, not independent
linguistic constructions. The old eight scripted controls are excluded.

The category describes the scenario. Score against the primary label and
the unordered set of act/topic pairs. A legacy nonanswer can have secondary
pairs. For synthetic mixed cases, the requested item is the primary label.
Unknown cases include near-domain vocabulary. New annotations were assigned
by construction and have not had independent review.

## Reproduction

Run from the repository root. The evaluation uses the checked-in scores.

```sh
python3 -B modules/contextus/tests/evaluate700.py
```

To regenerate the cases and scores, build contextus-intent-benchmark with
Machina llama.cpp enabled, then run the following commands. They replace the
fixture files. A different model or backend may change results.

```sh
export CONTEXTUS_EMBEDDING_CONFIG="$PWD/config/embedding.machina.json"
python3 -B modules/contextus/tests/dataset700.py
python3 -B modules/contextus/tests/prepare700.py build/modules/contextus/contextus-intent-benchmark
python3 -B modules/contextus/tests/evaluate700.py
```

The recorded model was EmbeddingGemma-2 Q8_0 with 768 dimensions. New
utterance and ambiguous clause scores are maximum cosine similarities to
the two original examples per label. New primary priors use the two-stage
unknown/multi-topic classifier with those cosine scores in millionths.
Legacy rows reuse the earlier Consilium priors and clause scores to preserve
the old decisions. Do not compare absolute numbers across datasets as an
isolated effect of calibration. Compare policies on the same 700 cases.
Rules means no clause overrides. All methods retain the shared prior fallback.

## Validation

Six grouped held-out folds pool one prediction per case. Each training fold
searches thresholds 0.60–0.90 and margins 0.01–0.15 in steps of 0.01. Collapse
equivalent override decisions on training rows only. Search the Cartesian
product across groups. Per-act grouping uses the competing embedding act.
Single-objective minimizes pair FP + FN. Multi-objective minimizes mixed
misses first, then maximizes pair micro-F1, then minimizes pair FP and mixed FP.
This preserves the old constraint whenever zero mixed misses is feasible.
Ties favor the smallest squared distance to 0.70/0.02, then numerical order.
Full fits are descriptive only. No test labels select thresholds.

- [Cases](cases.json) and [new cosine scores](scores.jsonl)
- [Training fits](fits.csv) with thresholds in hundredths
- [Held-out predictions](predictions.csv) and [metrics](metrics.csv)

## Findings

The conditional baseline without thresholds matched 477 primary labels and
113 of 200 mixed cases. Multi-objective global matched 470 and 111, per act
470 and 105, and per topic 465 and 99. No training split achieved full
mixed recall. Of 200 mixed examples, 18 explicit and 35 implicit examples
could not yield both acts even if each ambiguous decision independently
selected either its linguistic or embedding proposal. This upper bound
checks for an ask and a give from two distinct available decisions, including
fixed pairs. The resulting ceiling of 147/200 is optimistic because shared
thresholds couple decisions. Thresholds cannot restore missing candidates.

There are 194 disagreements across 700 cases. Whole-utterance priors are
preserved for ambiguous final sets, so a correct mixed prediction does not
imply a correct primary label. The 100 follow-up cases include only three
legacy replies. Their accuracy should not be interpreted as spontaneous
follow-up performance of an LLM.

## Independent extensions to conditional embedding

Run `python3 -B modules/contextus/tests/ablation700.py` to reproduce the
[paired predictions](ablation_predictions.csv) and [metrics](ablation_metrics.csv).
An optional path to contextus-intent-benchmark enables collection of missing
scores with CONTEXTUS_EMBEDDING_CONFIG. The recorded run embedded 25 additional
unique spans and saved [their scores](candidate_scores.jsonl). The worker
uses the same eight labels and sixteen reference examples. All 700 baseline
predictions must match the previous benchmark. Each branch starts from the
same conditional policy, without calibrated override thresholds.

- Semantic considers 208 alphabetic spans without lexical topic cues across
  all cases. Add the leading topic if its best cosine is at least 0.70 and
  exceeds the runner-up topic by 0.02. Use the linguistic act or, on fallback,
  the better scoring act. Whole-text fallback applies only to empty sets.
- Implicit interprets need, uncertainty and indirect request markers without
  a question mark as ask for lexical topics. Prioritize the last such request
  with one topic. This is a hand-authored rule evaluated on familiar templates.
- Open set rejects the primary intent and all pairs below a fold-specific
  threshold. Sort the maximum utterance similarities of known training cases
  and use index floor(0.05 times the count), zero-based. Other labels and the
  held-out fold do not contribute to the threshold. This tests rejection using
  known scores, not generalization to an independent unknown domain.

The 100 unknown scenarios and the 101 primary other labels differ because
case 62 is an implicit mixed example with primary other. Implicit gained 80
correct primary decisions on synthetic data, with no net gain on legacy cases.
The same six groups are retained. Only open set fits parameters. These
comparisons are retrospective and do not measure runtime latency.

## Combined extensions

Run `python3 -B modules/contextus/tests/ablation700.py` from the root.
The original ablation CSV files are frozen references. The script verifies
2,800 reference predictions and thresholds before writing the eight methods
to [predictions](combination_predictions.csv) and [metrics](combination_metrics.csv).
The same frozen scores and six folds apply. No weights were retuned.

When enabled, semantic retrieval fills missing lexical topics before implicit
request detection. A qualifying request can therefore use a retrieved topic.
Open-set rejection runs last and clears all pairs for the rejected utterance.
Primary accuracy compares one label per text. Precision, recall, micro-F1
and false positives count unique act/topic pairs per text. Unknown rejection
errors and mixed-act errors have separate columns.

Implicit plus open set reached 569/700 primary matches, with 145 false pairs.
Against implicit alone it corrected 42 primary predictions and lost 30.
Pair recall fell from 86.62% to 81.96%. Implicit alone retained the best
micro-F1 (82.72%). On the 72 legacy rows the same combination fell from
60 to 58 primary matches. These retrospective results depend on synthetic
template coverage. No additional model inference or timing was required.

## Selective gates

Run `python3 -B modules/contextus/tests/selective700.py` from the root to
reproduce [predictions](selective_predictions.csv) and [metrics](selective_metrics.csv).
Pass the benchmark binary as the first argument to collect missing scores.
One additional EmbeddingGemma clause score is saved in selective_scores.jsonl.
The script checks all 2,800 predictions from four implicit-based reference methods.

Selective semantic retrieval tries 96 of 208 unmarked alphabetic spans.
Require either no lexical topic in the utterance or a question/request/need cue
in the span, then retain the original cosine and margin gates (0.70 and 0.02).
Selective rejection checks only texts below the original fold threshold.
Keep a proposed pair when a matching clause supports its topic above threshold
or contains a single topic with explicit evidence for the predicted act.
Unmarked spans can support only their accepted generated topic when enabled.
If the original primary is removed, promote a sole survivor or use other.

Together the gates matched 597/700 primary labels. They rejected six known
labels and detected 55/101 other labels. The 72 legacy texts matched 60 primary
labels with pair micro-F1 0.8532, below implicit alone (0.8789). Timing was
not measured. These results use previously seen synthetic templates.
