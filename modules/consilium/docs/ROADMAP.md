# ROADMAP — Modul `consilium` (`Simulacrum::Consilium`)

## 1. Tujuan Arsitektur

`modules/consilium` menyediakan tiga komponen yang terpisah secara tegas:

1. **`intentio` (reaktif / *stateless*):** Memproses input melalui matriks pencarian **Gate 2 Dimensi (`Depth × Lane`)**, melakukan pencarian hybrid (*deterministic / lexical / semantic*) terhadap **Pack DB** melalui kontrak `IIntentRetriever` (**Opsi M2**), mengevaluasi *trigger* & *enrichment* secara 100% deklaratif, lalu memancarkan `EmittedIntention` terstruktur. Jika seluruh gate tidak menghasilkan intent aktif, `intentio` jujur melaporkan `active_count == 0`.
2. **`voluntas` (proaktif / *stateful*):** Menyimpan dan menjadwalkan graf/pohon entitas tunggal **`AgendaItem`** (**Opsi A2**) berbasis urgensi (`base_profile` + `additive overlays`), tenggat `Deferred`, hierarki `parent_id`, urutan `sequence_order`, dependensi kausal `depends_on`, dan `payload` opaque di memori maupun SQLite.
3. **`orchestration` (penghubung & adapter opsional):**
   - `consilium-coordinator`: penghubung tipis yang memproyeksikan `snapshot` `voluntas` terisolasi per sesi ke `intentio` lalu mendaftarkan hasil emisi (beserta `payload`, `parent_id`, `sequence_order`, `depends_on`) ke `voluntas`.
   - `memoria-adapter` *(opsional, Opsi M2)*: mengimplementasikan `IIntentRetriever` di atas `Simulacrum::Memoria::MemoriaStore`.
   - `machina-adapter` *(opsional, mode standalone)*: mengimplementasikan `EmbeddingAdapter` di atas `Simulacrum::Machina`.

**Batas tanggung jawab eksternal:** `consilium` **tidak** mengeksekusi aksi/tool, **tidak** menegakkan kebijakan eksekutor (`EmitPolicyHint` berada di luar `consilium`), **tidak** melakukan *prompt injection*, dan **tidak** membuat asumsi atas arsitektur sistem pemanggil di luarnya (termasuk bagaimana caller menangani kondisi `active_count == 0`).

---

## 2. Kontrak Skema JSON (`schema_version: 1`)

Seluruh skema lama (`version: 2..5`) dihapus dan diganti dengan 4 kontrak `schema_version: 1` yang dipisah berdasarkan perannya (*strict fail-fast*):

| Skema | Nama | Peran & Cakupan |
|---|---|---|
| **1A** | `IntentioConfig` | Konfigurasi global mesin `intentio`: batas matriks 2D (`max_depths`, `max_lanes_per_depth`), **LRU cache** (query cache, batas pack terbuka, anggaran RAM), kalibrasi embedding, `preprocess.split`, `enrich.emit_diagnostics`, batas `emit` global, serta daftar referensi Gate (1B). Tanpa data domain. |
| **1B** | `GateConfig` | Profil satu sel gate 2D `(depth, lane)`: `mode` (`deterministic` \| `lexical` \| `semantic` \| `hybrid` \| `trigger_only`), syarat masuk `when` (`StateTrigger` dengan `source: "state" \| "intent" \| "group"`), parameter `scoring` (`threshold`, `min_margin`, `top_k`, `use_reranker`), dan daftar `packs[]` (ID/path Skema 1C) yang dipasang ke gate tersebut. |
| **1C** | `IntentPackConfig` | Konfigurasi satu Pack DB (`pack_id` = `group_id`): `storage` & `residency` (`pinned_ram` \| `on_demand` \| `cold`), default scoring pack, serta aturan deklaratif lokal (`cues`, `aliases`, `triggers` `guards`/`derived`, `enrich`, `emit_rules`). Tanpa posisi `depth`/`lane` agar pack dapat dipakai ulang lintas gate. |
| **Pack DB** | Intent Records | Daftar entri intent (`key`, `pack_id`, `patterns`, `examples`, `negative_examples`, `threshold`, `metadata`) beserta indeks leksikal & vektornya yang disimpan di DB masing-masing pack melalui `IIntentRetriever`. |
| **2** | `AgendaItem` Batch | Format datar JSON untuk `AgendaItem` (`ref`/`parent_ref`/`depends_on_refs` untuk pembuatan atomik, atau `id`/`parent_id`/`depends_on` untuk ekspor, plus `payload`) yang terpetakan 1-to-1 ke 4 tabel SQLite `voluntas`. |

---

## 3. Invarian Arsitektur

1. **Isolasi Submodul:** `intentio` dan `voluntas` tidak saling *include* atau *link*; `consilium-coordinator` satu-satunya penghubung.
2. **Bebas Ketergantungan Berat di Core:**
   - `intentio` tidak bergantung pada SQLite, `memoria`, `machina`, atau `llama.cpp`.
   - `voluntas` tidak bergantung pada `intentio`, `memoria`, `machina`, atau `llama.cpp` (`SQLite3` dan `nlohmann_json` bersifat `PRIVATE`).
3. **DAG `intentio` (Opsi B):** Level 0 `intentio-types`; Level 1 sejajar `intent-recognizer` dan `intention-emitter` (masing-masing hanya bergantung pada `intentio-types`); Level 2 `intent-pipeline`.
4. **100% Deklaratif & Nol Peran Ganda:** Tidak ada `EmitPolicyHint`, tidak ada `evaluate_reply()`, tidak ada `GoalRecord` terpisah, tidak ada `UrgencyHookFn`, tidak ada callback C++ di recognizer/emitter, tidak ada `store()` backdoor atau hot-swap `open_sqlite()`/`attach_sqlite()` di `VoluntasEngine`.
5. **Semantik Gate 2D-A (`Depth × Lane`):** `depth` berjalan menaik (`0 -> 1 -> 2 -> ...`) dengan *barrier* sinkronisasi per `depth`; seluruh `lane` pada `depth` yang sama berjalan independen terhadap *snapshot* `depth < d`. `intent.active_count`, `intent.active_names`, dan `intent.active_groups` diperbarui segar di setiap *barrier*.
6. **Integritas Kausal & Identitas:** `emitted_id` bersifat **monotonic** (unik lintas turn); `parent_id`, `sequence_order`, `depends_on`, dan `payload` dipertahankan utuh hingga SQLite. `top_k` tidak pernah membuang intent `accepted`.
7. **Isolasi Multi-Sesi:** `snapshot(now_ms, session_id)` dan `apply_directive()` memvalidasi kepemilikan sesi termasuk saat `target_id > 0`.
8. **Gate Build & Kualitas:** C++17, `-Wall -Wextra -Wpedantic -Werror`, CTest lulus 100%, sanitizer bersih, dan `git diff --check` bersih.

---

## 4. Rencana Tahapan & Target (*Milestones*)

| Tahap | Cakupan | Target Utama | Exit Gate |
|---|---|---|---|
| **Tahap 1** | `voluntas` (`voluntas-types`, `agenda-store`, `voluntas-runtime`) | • Opsi A2: entitas tunggal `AgendaItem` + `payload` (hapus `GoalRecord`, `evaluate_reply`, `UrgencyHookFn`, `VoluntasSkeleton`, `store()` backdoor, `open_sqlite`/`attach_sqlite` engine).<br>• `IAgendaStore` (9 metode) + SQLite 4 tabel (`voluntas_meta`, `voluntas_items`, `voluntas_item_deps`, `voluntas_revisions`) + perbaikan konkurensi & null-check.<br>• Utilitas JSON bebas Skema 2 (`parse_agenda_batch_json` / `serialize_agenda_json`).<br>• `IVoluntasEngine` penuh (*pure virtual*), urgensi `base` + `additive overlays`, isolasi sesi (`snapshot` + `apply_directive`), fix *busy-wake loop* `Deferred`, fix `NaN` `std::sort`, propagasi `Cancelled` ke anak & `depends_on`. | Semua unit test `voluntas-types`, `agenda-store`, `voluntas-runtime`, dan `voluntas-isolation` lulus dengan `-Werror`. |
| **Tahap 2** | `intentio` (`intentio-types`, `intent-recognizer`, `intention-emitter`, `intent-pipeline`) | • Skema 1A (`IntentioConfig`), 1B (`GateConfig`), 1C (`IntentPackConfig`) `schema_version: 1` + validasi 2 tahap (*parse* -> *link* & DAG, tolak *fail-fast* field usang/terlarang).<br>• Matriks Gate 2D-A (`Depth × Lane`) + filter `ConditionSource::Group` + `intent.active_count`/`active_names`/`active_groups`.<br>• Opsi M2: `IIntentRetriever` + `InMemoryIntentRetriever` (dengan LRU cache, MRL, centering, sanitasi `NaN`, `lexical_fallback`).<br>• Core `IntentRecognizer` *stateless* (`const process()`), `ProceduralStepStream` opsional, `top_k` aman.<br>• `IntentionEmitter` deklaratif murni, monotonic `emitted_id`, `EmitScope` (`PerUnit`/`Turn`), `parent_rule`, `depends_on_rules` kausal, *short-circuit* saat `Disabled`. | Semua unit test `intentio-types`, `intent-recognizer`, `intention-emitter`, `intent-pipeline`, dan `intentio-isolation` lulus dengan `-Werror`. |
| **Tahap 3** | `orchestration` & Facade (`consilium-coordinator`, `memoria-adapter`, `machina-adapter`, `CMakeLists.txt`) | • `ConsiliumCoordinator` tipis: 1 pipeline + 1 shared `IVoluntasEngine`, `TurnInput::parent_id`, `TurnOutcome::dispatch_errors`, proyeksi `snapshot(now_ms, session_id)`, *auto-packing* `{"target", "params", "metadata"}` ke `AgendaItem::payload`.<br>• `consilium-memoria-adapter` (`MemoriaIntentRetriever` di atas `MemoriaStore`: `pack_id` <-> `sector_id`, `pin_sector`/`unpin_sector`, `LexicalFallback`, `RerankerAdapter`).<br>• Perbaikan *concurrency race* `shutdown()` vs `generate()` dan `try/catch` `initialize_shared()` pada `machina-adapter`.<br>• Pembaruan seluruh tes facade, behavior, E2E loop, live embedding, dan kalibrasi. | Seluruh CTest `consilium` (termasuk isolasi, facade, E2E, dan opsional `memoria-adapter` / `machina-adapter`) lulus dengan `-Werror`. |
| **Tahap 4** | Hardening & Integrasi Consumer | • Matrix build (`INTENTIO`-only, `VOLUNTAS`-only, full, dengan/tanpa `memoria-adapter` & `machina-adapter`).<br>• Uji ASan/UBSan/TSan pada jalur konkurensi `SqliteAgendaStore`, `VoluntasEngine`, dan `MachinaEmbeddingAdapter`.<br>• Integrasi ke modul consumer di repositori induk. | Matrix build & sanitizer hijau tanpa warning/race. |

---

## 5. Pelacakan Penutupan Bug Kritis Audit

| # | Bug Kritis | Tahap Penutupan |
|---|---|---|
| 1 | Cross-session goal hijacking (`snapshot` + `apply_directive`) | Tahap 1 & Tahap 3 |
| 2 | Bypass `EmitPolicyHint::RequireConfirmation` | Tahap 2 (dihapus; dipindah ke luar `consilium`) |
| 3 | `SqliteAgendaStore` data race & null-pointer dereference | Tahap 1 |
| 4 | `MachinaEmbeddingAdapter` `shutdown()` vs `generate()` race | Tahap 3 |
| 5 | Deadlock `VoluntasEngine::urgency_hook_` | Tahap 1 (dihapus) |
| 6 | `ConsiliumCoordinator` mengabaikan hasil `evaluate_reply()` | Tahap 1 & Tahap 3 (dihapus) |
| 7 | Siklus dependensi, korupsi lintas-klausa, & `id == 0` | Tahap 2 & Tahap 3 |
| 8 | Infinite busy-wake loop & bypass pause item `Deferred` | Tahap 1 |
| 9 | `std::sort` UB pada nilai `NaN` (embedding & urgency) | Tahap 1 & Tahap 2 |
| 10 | Goal tertutup tak terlihat di `snapshot()` & `depends_on` tak ditegakkan | Tahap 1 |
| 11 | Kill-switch bypass saat recognizer `Disabled` | Tahap 2 |
| 12 | Tabrakan `emitted_id = "emit-0"` lintas turn | Tahap 2 |
