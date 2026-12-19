# Machina Feature Verification Checklist

Purpose: track feature-by-feature verification across sessions. Update a checkbox only after running the listed behavior against the current source. A passing unit test is not evidence for an untested live-backend path.

Status legend: `[x]` verified; `[ ]` not verified in the current record; `[!]` known issue or follow-up required.

## Latest verification snapshot

- LRU model quota: `[x]` Live-tested with three GGUF models and `max_loaded_models=2`. Pending admission reserves capacity; the idle least-recently-used model is evicted before the new model loads. The observed resident count stayed at or below 2.
- Pinned model: `[x]` Live-tested with `pin_in_memory=true`. The pinned model remained resident under pressure; after `unpin_model()`, it became eligible for LRU eviction. Resident count stayed at or below 2.
- Preload: `[x]` Mock-driver tests plus live llama.cpp probe covered Lazy (no eager load), Sequential under quota, pinned-model preservation, missing-model recovery, and Concurrent loading under `max_loaded_models=2`. Live probe observed 2 residents for quota 2 in both sequential and concurrent runs.
- Core and llama CTest: `[x]` Most recent recorded run passed 2/2 tests with live LLM and embedding model paths set.
- RAM measurement: process `VmRSS`/`VmHWM` and system `MemAvailable` were printed at each live model stage. These are process/system measurements, not model-only allocations.
- Verification Gate 5C: still open. Do not mark the roadmap phase complete until all gate criteria are independently reviewed and satisfied. In particular, confirm the required `.llmcache` prefix-prefill/save/suffix-prefill lifecycle before sign-off.
- Future enhancement: backend-aware generation pause/resume is planned, not implemented. A backend must explicitly advertise and implement safe suspension/resumption; cancellation is not a substitute.
- `modules/machina/docs/ROADMAP.md` currently has stale-looking 5B/5C scheduled statuses relative to source/test work. It was not changed as part of the LRU/pin tests; reconcile it only after checking every relevant gate.

## 1. Public API and configuration

- [ ] Configure from `MachinaConfig` and JSON files; verify defaults and backend-specific option isolation.
- [ ] Validate malformed configuration, invalid options, missing model paths, and unsupported modality/backend errors.
- [x] Preload one model and a list of models; verify `Lazy`, `Sequential`, and `Concurrent` load strategies.
- [ ] Verify `shutdown()` rejects new work and releases/wakes outstanding work safely.

## 2. Generation API and events

- [ ] Synchronous `generate()` for each supported modality.
- [ ] Asynchronous `generate_async()`, result retrieval, cancellation before start and during generation.
- [ ] Event lifecycle/order: `Started`, `PromptReady`, content/reasoning/audio/segment/embedding events, optional `Metrics`, and terminal event.
- [ ] `subscribe()`/`unsubscribe()`; callbacks receive events and do not fire after unsubscribe.
- [ ] Stop strings across token/chunk boundaries; verify matched stop and finish reason.
- [ ] Metrics fields and event emission when `collect_metrics` is enabled.

## 3. Model residency, sessions, and memory

- [x] LRU model eviction and strict `max_loaded_models` quota, including eviction before a pending model admission.
- [x] `pin_in_memory` protects a resident model; `unpin_model()` makes it evictable again.
- [x] Residency-gate unit coverage: concurrent distinct-model admission, shared same-model slots, active lease accounting, queue timeout, and queue-full rejection (`machina_core_tests`). Live concurrent GGUF admission/RAM stress remains untested.
- [x] `preload()` behavior under quota, pinning, load errors, and concurrent strategy. Mock-driver core tests and live llama.cpp preload probe passed; see command below.
- [ ] Session limits and configured LRU/FIFO/None eviction policy; idle timeout.
- [ ] Measure RSS and `MemAvailable` for repeated load/use/evict cycles; distinguish model mappings, context allocations, and allocator/page-cache retention.

## 4. LLM behavior and cache

- [ ] Text and chat input, chat template, system prompt, and per-request overrides.
- [ ] `<think>`/reasoning parsing with stripping enabled and disabled; initial thinking state.
- [ ] Sampler options, token limit, repeat-token guard, grammar, and banned-token handling; verify unsupported capabilities fail explicitly.
- [ ] Session KV reuse, reset, `anchor_turn`, and `prepare_prefix_only` constraints.
- [ ] Persistent `.llmcache`: first run/save, reset and restore hit, wrong model/config isolation, corrupt/invalid cache handling.
- [ ] Review snapshot lifecycle against the required stable-prefix prefill -> save snapshot/cache -> suffix prefill sequence.

## 5. Batch and embedding

- [ ] `generate_batch()` and async batch API; correct per-item result, error, cancellation, and input index.
- [ ] Native multi-sequence batch and fallback path; verify execution-group counters and event order.
- [ ] Batch `fail_fast`, per-item abort propagation, and cancellation of remaining items.
- [ ] Batch coalescing: max batch size, timeout, concurrent producers, cancellation, and shutdown.
- [ ] Embedding single/batch output, pooling, dimensions, normalization, and `EmbeddingIdentity`.
- [ ] Embedding result cache miss -> hit -> invalidation; verify cached result and metrics.

## 6. Backend-specific smoke tests

- [ ] `llama_cpp` LLM: sync/async, stream, stop strings, KV/session, `.llmcache`, and continuous multi-sequence batch.
- [ ] `llama_cpp` embedding: single, batch, cache hit, identity, and encoder-only path.
- [ ] `open_rknpu2` LLM: option validation, native-format model load, real generation on target hardware.
- [ ] `sherpa_onnx` STT: option/config validation, audio input, segments/transcript, and live WAV inference when fixtures are available.
- [ ] `sherpa_onnx` TTS: option/config validation, text input, audio chunks/output, cancellation, and live inference when models are available.
- [ ] Backend isolation build matrix: zero-backend, each backend alone, and all supported backends together.

## Future plan: backend-aware pause/resume for generation

Status: planned only. `GenerateHandle` currently supports cancellation and waiting; it does not suspend and resume an in-flight generation.

Design and verification gates before implementation:

- [ ] Add an explicit backend capability/contract for safe pause and resume. Unsupported backends must report unsupported rather than pretending to pause.
- [ ] Define backend-specific safe suspension points and the state that must survive them (for example sampler state, KV/session state, pending token, and stream lifecycle).
- [ ] Keep pause/resume distinct from cancellation, shutdown, and queueing a request before it starts; do not silently restart from the prompt and call it resume.
- [ ] Specify handle behavior and events for pause requested, paused, resumed, completion, cancellation, and backend failure, including races between these transitions.
- [ ] Add deterministic contract tests for a pause-capable mock backend and unsupported-backend behavior; add native pause/resume smoke tests for each backend that claims support.
- [ ] Measure pause latency, resume latency, memory retained while paused, and correctness of the final output against uninterrupted generation.

Do not expose pause/resume as a general `Machina` guarantee until each claiming backend passes its own safety and resumption tests.

## Reproduction commands used on the current development machine

Build the core and llama test executables:

    cmake --build /home/edelweiss/.hermes/cache/scratch/build-machina-llama --target machina-core-tests machina-llama-tests -j4

Run core plus live llama tests (set model paths that exist on the machine):

    SIMULACRUM_LLAMA_LLM_MODEL=/media/edelweiss/nvme/Documents/llm/josiefied-qwen3-0.6b-abliterated-v1.q8_0/josiefied-qwen3-0.6b-abliterated-v1.q8_0.gguf \
    SIMULACRUM_LLAMA_EMB_MODEL=/media/edelweiss/nvme/Documents/llm/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf \
    ctest --test-dir /home/edelweiss/.hermes/cache/scratch/build-machina-llama --output-on-failure

Run the dedicated live quota and pin probes (they are selected by environment variable; CTest does not invoke these modes automatically):

    SIMULACRUM_LLAMA_LRU_TEST=1 /home/edelweiss/.hermes/cache/scratch/build-machina-llama/machina-llama-tests
    SIMULACRUM_LLAMA_PIN_TEST=1 /home/edelweiss/.hermes/cache/scratch/build-machina-llama/machina-llama-tests
    SIMULACRUM_LLAMA_PRELOAD_TEST=1 /home/edelweiss/.hermes/cache/scratch/build-machina-llama/machina-llama-tests

The probe uses EmbeddingGemma-300M, Qwen3-Embedding-0.6B, and josiefied-Qwen3-0.6B paths under `/media/edelweiss/nvme/Documents/llm/`. Update paths if moving to another host.

## Handoff procedure

1. Read this checklist and `modules/machina/docs/ROADMAP.md` before testing.
2. Choose one unchecked item; inspect its implementation and existing tests before changing code.
3. Run the narrow test first, then the relevant module build/CTest and live smoke if the feature depends on a backend/model.
4. Record the exact command, model/config used, output/metrics, and any failure here. Do not mark a phase complete based only on this checklist.
5. Do not commit or mark a roadmap gate complete unless explicitly requested and all gate requirements have passed.
