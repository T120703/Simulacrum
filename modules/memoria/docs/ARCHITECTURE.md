# Simulacrum Memoria Architecture

`modules/memoria` unifies cognitive memory storage, pinned RAM sectors, hybrid vector + lexical indexes, a two-level H-CSR association graph, instruction-based asymmetric search (EmbeddingGemma 2 + MRL), and recall/grounding while separating Primitives from Orchestration.

## 1. The Four Residency Strata

| Memoria (`ResidencyTier`) | Disk | RAM | Purpose |
| :--- | :--- | :--- | :--- |
| `ephemeral_ram` | 0 files | `LockedBuffer` + optional `mlock` and `secure_zero` | Session scratchpad / sensitive context |
| `pinned_ram` | `sectors/<sector>/records.sqlite` | Preloaded on `open()`, write-through, not LRU-evicted | `persona`, `instruction`, `user_profile`, traits |
| `on_demand` | `sectors/<sector>/` | Vector LRU (`VectorStoreManager`), text on demand | `decision`, `fact`, `procedure`, `doc_anchor`, RAG |
| `cold` | `sectors/<sector>/records.sqlite` | 0 vector RAM, `searchable=false` | `episode`, deep history archive |

## 2. Text-First Principle
- `sectors/<sector>/records.sqlite` is the sole source of truth (100% text and JSON in three zones: `system`, `metadata`, `llm_content`).
- The search index (`vectors.sqlite` per sector and shared `lexical/lexical.sqlite`) is a disposable derived cache protected by `FingerprintGuard`, rebuildable when the embedding model or prefix changes.

## 3. Strict Acyclic Dependency DAG
- **Level 0**: `common-types`, `locked-memory`
- **Level 1**: `lexical-index`, `hcsr-graph`, `schema-registry`, `embedding-contract`, `recall-scoring`
- **Level 2**: `vector-index` (`common-types`, `locked-memory`), `pinned-cache` (`common-types`, `locked-memory`, `schema-registry`)
- **Level 3**: `orchestration/memoria-engine` (`Simulacrum::MemoriaCore`, no `llama.cpp`) and `orchestration/runtime-adapters` (`Simulacrum::Machina`)
- **Level 4**: `Simulacrum::Memoria` (`MemoriaCore` + `MachinaAdapter`)

## Sector directories

By default, records and vectors live under `<storage_dir>/sectors/<sector_id>/`.
The optional `sector_namespaces` map replaces the first directory component for
specific sector IDs. Use a single alphanumeric name with underscores or hyphens.
Configure the mapping before first use and keep it stable when reopening a store.
Changing a mount does not migrate existing files. With fingerprint isolation, each
sector keeps `vectors/<space_hash>/vectors.sqlite`.

Existing Memoria databases at `shards/<id>.sqlite` or
`search_index/[<space_hash>/]<id>_vec.sqlite` take precedence for that file.
The engine leaves their SQLite journal files in place. This compatibility covers
the previous Memoria layout. It does not convert databases of the archived
memory engine.
