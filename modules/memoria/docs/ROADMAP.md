# ROADMAP: `modules/memoria`

- [x] **Phase 0**: Module skeleton, `docs/ARCHITECTURE.md`, `common-types`, `locked-memory` + unit tests.
- [x] **Phase 1**: `primitives/vector-index` (audit fixes + `update_metadata`, `candidate_ids`, `score_stats`, `pin_store`), `primitives/lexical-index` (SQLite inverted BM25/IDF/OOV without FTS5), `primitives/hcsr-graph` (decoupled + `shared_ptr` LRU).
- [x] **Phase 2**: `primitives/schema-registry` (JSON v1/v2 `sectors` + `templates`), `primitives/embedding-contract` (EmbeddingGemma 2 asymmetric prompts + MRL + `FingerprintGuard`), `primitives/pinned-cache` (5 generic RAM indexes + budget), `primitives/recall-scoring` (pure math, 0 I/O).
- [x] **Phase 3**: `orchestration/memoria-engine` (`CoordinatorDB`, `ShardManager`, `SearchIndexCoordinator`, `RecallOrchestrator`, `EventBus`, `MemoriaStore`) → `Simulacrum::MemoriaCore`.
- [x] **Phase 4**: Machina embedding adapter + MRL → `Simulacrum::Memoria`, without `runtime-engine`.
- [ ] **Phase 5**: 150-record GGUF calibration (`embeddinggemma-2-Q8_0.gguf`) and lock `config/memoria.json` only after criteria pass.
- [ ] **Phase 6**: Migrate `modules/cognitive-engine` (`MemoriaCore`) and `apps/agent-app` (`Memoria`), live LFM3 `VmHWM` and `max_concurrency=1` tests, deprecate old modules.
