# Audit Consilium untuk Selective Both dan Dialogue State

**Keputusan** — Pertahankan IntentRecognizer. Konfigurasi cukup untuk sebagian aturan per unit. Untuk mereplikasi eksperimen, pemanggil perlu mengelola skor, keputusan lintas unit, dan state percakapan. Kesetaraan prediksi belum diuji.

## Batas implementasi

| Perilaku eksperimen | Fasilitas native | Pekerjaan di luar recognizer |
|---|---|---|
| Pemisahan klausa | SplitConfig menggunakan delimiter dan konektor literal, min_clause_chars dan max_units. | Pertahankan tanda tanya dan posisi klausa untuk meniru BOUNDARY. Delimiter yang dipakai untuk memisah dihapus. |
| Act, topic, implicit | Pack, cues, guards, derived, enrich dan TriggerOnly dapat menggabungkan sinyal yang sudah diketahui. | Normalisasi, regex NEED dan speech_act, penanganan nonjawaban dan prior berbasis fase. Cues memakai pencarian substring peka kapital. |
| Seleksi pencarian | Gate Deterministic, Lexical, Semantic, Hybrid dan TriggerOnly. when bisa membaca state, intent atau grup. | Hitung ada atau tidaknya topik pada seluruh ujaran untuk eligible(). Tiap unit memulai aktivasi sendiri. |
| Seleksi kandidat topik | Skor per match, threshold gate, override pack, batas bawah record, min_score untuk aktivasi. | Agregasi maksimum ask/give per topik, urutkan topik berbeda, syarat terbaik ≥ 0,70 dan selisih ≥ 0,02. |
| Selective open-set | Tidak ada match aktif dapat dipetakan ke other jika status Success. Ada juga guard dan intent turunan. | Bandingkan confidence ujaran penuh dengan ambang lama, lalu selamatkan pasangan per klausa menurut bukti eksplisit atau skor. Tentukan primary terpisah dari himpunan pasangan. Jangan petakan Disabled, NotReady atau error ke other. |
| Dialogue State | IntentQuery.state menerima string dari pemanggil. Kombinasi pending, focus dan cue dapat memicu intent turunan. | Simpan himpunan topik per sesi dan context, tangani jawaban, konfirmasi, koreksi, pergantian topik, kedaluwarsa dan reset. Aturan turunan menambah match dengan skor 1, bukan pengganti otomatis untuk prediksi yang bertentangan. |

## Temuan yang memengaruhi kesetaraan

1. [Recognizer](../../../consilium/submodules/intentio/primitives/intent-recognizer/src/intent_recognizer.cpp) membaca snapshot awal setiap depth. Letakkan konsumen cue/enrich pada depth berikutnya. Enrich tidak menimpa nilai yang sudah ada. Baca state lokal melalui units, bukan hanya state agregat. Aktivasi grup mengacu pada pack_id. Definisi yang mereferensikan intent harus mempunyai identitas katalog yang valid.
2. [finalize_matches](../../../consilium/submodules/intentio/primitives/intent-recognizer/include/consilium/intentio/recognizer/match_scoring.hpp) membandingkan kandidat selain pemenang terhadap skor pertama. Pada 0,78 / 0,77 / 0,72, threshold 0,70 dan min_margin 0,02, yang lolos adalah 0,78 dan 0,72. Algoritma eksperimen menolak penambahan topik jika dua skor pertama mewakili topik berbeda. top_k membatasi hasil tertolak pada tahap ini. Jangan mengandalkan top_k=1 untuk memilih satu primary.
3. [Adapter Memoria](../../../consilium/submodules/orchestration/memoria-adapter/src/memoria_intent_retriever.cpp) menggabungkan patterns dan examples dalam satu dokumen per record, lalu memakai hit.score. [Benchmark](../../tests/benchmark_intent.cpp) mengambil maksimum cosine contoh individual. Ambang 0,717447 dari dataset natural tidak otomatis berlaku untuk Memoria. Untuk replikasi, gunakan penyedia skor per contoh dengan referensi dan normalisasi yang sama. IIntentRetriever dapat diinjeksi langsung ke recognizer, tetapi SearchRequest tidak membawa SystemState. Hindari state global dalam retriever.
4. [Pipeline](../../../consilium/submodules/intentio/orchestration/intent-pipeline/src/intent_pipeline.cpp) langsung memanggil emitter. [Coordinator](../../../consilium/submodules/orchestration/consilium-coordinator/src/consilium_coordinator.cpp) memproyeksikan status agenda Voluntas dan melakukan dispatch. Agenda tidak menyediakan pending dan focus eksperimen. Resolusi yang mengubah keputusan harus selesai sebelum emisi atau dispatch.
5. [Runtime](../../src/runtime.cpp) membangun MemoriaIntentRetriever sendiri. Ia memasok query.text saja dan memetakan match yang diterima menurut pack ke Entry. Profil mengatur waktu aktivasi, tanpa memasukkan fase ke query.state. Runtime::run_turn tidak menyediakan titik injeksi resolver. Merujuk definisi saja juga tidak mengimpor contoh ke store.

## Jalur minimal tanpa perubahan produksi

Gunakan [Contextus::assemble_at](../../include/contextus/contextus.hpp) dengan IntentProvider milik pemanggil. Provider menerima sektor saja. Tangkap teks, fase dan identitas sesi dari pemanggil serta pasok MemoriaProvider bila diperlukan. Sediakan sendiri store dan retriever karena milik Runtime bersifat privat.

1. Ambil snapshot per percakapan. Jalankan recognizer dengan state eksplisit. Untuk aturan native gunakan pack terpisah bagi bukti internal dan hasil akhir.
2. Jalankan strategi yang dipilih. [Selective Both](../../tests/selective700.py) memakai [klasifikasi klausa](../../tests/ablation700.py). [Dialogue State](../../tests/context_natural.py) diuji di atas Implicit + Open-set. Kombinasi keduanya masih hipotesis.
3. Simpan satu hasil per peristiwa, distribusikan per sektor dengan ID entri unik. Perbarui state sekali setelah assembly berhasil, sebelum memproses ujaran berikutnya. Jangan memperbarui per sektor atau berdasarkan entri yang tersisa setelah pembatasan token.
4. Untuk meniru eksperimen, amati kedua fase sesuai urutan. Pending diganti oleh pertanyaan hasil akhir saat ini, focus memakai topik terakhir yang tidak kosong. Jika hanya satu fase aktif, tentukan kebijakan melewatkan balasan. Isolasi sesi, urutkan peristiwa, dan reset pada percakapan baru.

## Verifikasi

Dari root repositori dengan shell POSIX, jalankan perintah berikut.

```sh
cmake -S modules/consilium -B /tmp/consilium-audit -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/consilium-audit -j4
ctest --test-dir /tmp/consilium-audit --output-on-failure
cd modules/consilium
P=submodules/intentio/primitives
L=/tmp/consilium-audit/$P
c++ -std=c++17 -I$P/intent-recognizer/include -I$P/intentio-types/include ../contextus/docs/native-audit/probe.cpp "$L/intent-recognizer/libconsilium-intentio-recognizer.a" "$L/intentio-types/libconsilium-intentio-types.a" -pthread -o /tmp/consilium-audit/probe && /tmp/consilium-audit/probe
```

Hasil audit lokal mencakup 17/17 tes Consilium default, 2/2 tes Contextus pada build integrasi terpisah dan 6/6 pemeriksaan probe. [Probe](probe.cpp) menggunakan InMemoryIntentRetriever dan vektor terkontrol untuk memeriksa alur keputusan. Jalur Memoria ditinjau melalui kode dan tes runtime yang tersedia. Belum ada pengukuran akurasi native, kesetaraan skor backend, atau validasi kombinasi dua strategi.

Validasi lanjutan yang paling informatif adalah membandingkan per ujaran pada 81 kasus yang sudah dilabeli, dengan skor referensi yang sama dahulu, kemudian backend Memoria. Pisahkan perbedaan segmentasi, skor, penerimaan pasangan, primary dan transisi state. Uji juga dua sesi berselang-seling, pengulangan panggilan dan beberapa sektor dalam fase yang sama.
