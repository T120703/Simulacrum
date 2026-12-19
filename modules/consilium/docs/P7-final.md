# Consilium vNext · P7.1–P7.5

18 Desember 2026. Ketujuh kasus [audit awal](P7.md) sudah memiliki tes regresi dan lulus pada build lengkap. Tahapan berikut mempertahankan pemisahan Intentio, Voluntas dan adapter eksternal.

## P7.1 dan P7.2

| Kasus | Perubahan | Bukti |
|---|---|---|
| A1 | Pembacaan SQLite memakai panjang byte eksplisit termasuk NUL. | Payload tiga byte tetap utuh pada get, list dan pembukaan ulang file. |
| A2 | Setelah pembatalan transitif, engine memeriksa semua induk terdampak. | Semua anak cancelled menghasilkan Blocked dengan children_cancelled. Kombinasi completed dan cancelled menghasilkan Pending. |
| A3 | Kandidat menunggu produsen grup dalam gate yang sama. Validasi DAG menyertakan dependensi grup. | Kedua urutan pack menghasilkan aktivasi sama, termasuk not_active. Siklus ditolak. |
| A4 | Depth dan dimensi matriks diperiksa sebelum konversi ke int. | Depth 4294967296 ditolak. |
| A5 | Parser agenda membandingkan nilai versi asli dengan 1. | Versi 4294967297 ditolak. |
| A6 | Update engine memeriksa keterjangkauan ID sendiri. Batch memeriksa graf setelah ref dipetakan. | Self-dependency, siklus tidak langsung dan batch siklik ditolak. |
| A7 | Sesudah guard, setiap gate memilih kandidat ditolak berdasarkan skor dan kunci. | top_k 1 mempertahankan satu kandidat ditolak. Kandidat accepted tetap dipertahankan. |

## P7.3 · Konfigurasi dan integrasi

Contoh bagian konfigurasi Intentio untuk pencarian semantic murni dan cache frame:

```json
{"schema_version":1,"cache":{"frame_cache_size":16,"semantic_fallback":false}}
```

- Cache frame LRU menyimpan hasil pencarian lexical dan deterministic selama satu pemanggilan process. Kapasitas default 0. Pack cold dan pencarian vektor melewatinya. Batas ini dihitung dalam entri. Memori sementara frame berada di luar anggaran data residen retriever.
- semantic_fallback eksplisit berlaku pada kedua backend. Jika dihilangkan, standalone mengikuti lexical_fallback dan Memoria mempertahankan semantic murni.
- Memoria memakai BM25 untuk lexical dan menggabungkan kandidat lexical dengan vektor pada hybrid. Deterministic tetap mencocokkan pola. Opsi baru SearchQuery tidak aktif bagi pemanggil lama.

Contoh bagian konfigurasi Memoria sebelum membuka store:

```json
{"search_index":{"per_sector_ram_bytes":8388608,"sector_limits":{"pack-alpha":4194304}}}
```

Kunci sector_limits adalah ID sektor Memoria. Batas efektif merupakan nilai terkecil antara batas per sektor dan override positif. SearchIndexCoordinator meneruskannya ke konfigurasi VectorStoreManager untuk sektor persisten. Jika ram_budget_bytes pack nonnol dan lebih kecil daripada batas efektif, adapter menolak mount atau upsert sebelum penggantian record. Sesuaikan sector_limits saat membuka store. Anggaran mencakup indeks vektor sektor, sedangkan SQLite, model, memori sementara dan cache pinned memiliki pengaturan tersendiri.

## P7.4 · Konsolidasi dan konkurensi

- Pembaruan state unit dan turn memakai refresh. Perhitungan biaya entri cache global dan per pack memakai cache_bytes.
- process_turn menolak session_id kosong melalui dispatch_errors sebelum mengambil snapshot atau menulis agenda. Pemanggilan langsung snapshot tanpa sesi tetap memberikan tampilan global untuk kompatibilitas.
- SQLite mengunci perubahan koneksi sepanjang open, attach dan close. Pengujian mencakup koneksi sendiri, koneksi pinjaman dan akses bersamaan.
- Empat coordinator berbagi satu pipeline dan engine. Setiap sesi menghasilkan 32 agenda. Tes memeriksa 128 ID unik dan jumlah agenda per sesi.

## P7.5 · Verifikasi

| Konfigurasi | Hasil |
|---|---:|
| Consilium dengan kedua adapter, termasuk EmbeddingGemma GGUF langsung | 22/22 |
| Consilium tanpa adapter | 17/17 |
| Intentio saja | 8/8 |
| Voluntas saja | 4/4 |
| Memoria standalone tanpa adapter embedding eksternal | 12/12 |
| ThreadSanitizer untuk behavior dan agenda store | 2/2 |
| Behavior dan dua regresi P7 diulang 20 kali per tes | 60/60 |

Jalankan ulang dengan `ctest --test-dir <build> --output-on-failure`. Untuk uji GGUF, tetapkan SIMULACRUM_CONSILIUM_EMB_MODEL ke berkas model lokal. Tes regresi [Intentio](p7/intent.cpp) dan [Voluntas](p7/agenda.cpp) juga bisa dijalankan dengan `bash docs/p7/run.sh <build>` dari modules/consilium untuk build statis Linux.

Hasil antar konfigurasi saling tumpang tindih. ThreadSanitizer mencakup dua target C++ yang diuji. Hasil ini tidak mengukur RSS proses, membuktikan semua interleaving thread atau mencakup setiap kombinasi aturan deklaratif.

## Berkas implementasi

- Intentio mencakup intent_definition.hpp/.cpp, intent_retriever.cpp, embedding_adapter.hpp, intent_recognizer.cpp dan intent_pipeline.cpp.
- Voluntas mencakup agenda_store.hpp/.cpp, agenda_json.cpp dan voluntas_engine.cpp.
- Orkestrasi mencakup consilium_coordinator.cpp dan memoria_intent_retriever.hpp/.cpp.
- Memoria mencakup memoria_config.hpp/.cpp, memoria_types.hpp, memoria_store.hpp/.cpp dan search_index_coordinator.cpp.
- Pengujian dan integrasi mencakup CMakeLists.txt Consilium, dua tes di docs/p7, test_agenda_store.cpp, test_consilium_behavior.cpp, test_memoria_intent_retriever.cpp dan test_storage_coordinators.cpp.
