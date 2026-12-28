# Uji Consilium dengan konfigurasi native

Jalankan dari root repositori. Gunakan build integrasi yang menyediakan target contextus-live-tests, adapter Machina dan backend llama.cpp. BUILD_DIR menunjuk direktori build dan BIN menunjuk executable hasil kompilasi.

```sh
cmake --build "$BUILD_DIR" --target contextus-native-intent
export CONTEXTUS_EMBEDDING_CONFIG="$PWD/config/embedding.machina.json"
python3 -B modules/contextus/tests/native_config.py
python3 -B modules/contextus/tests/native_natural.py "$BIN"
```

Worker C++ memanggil parse_definitions dan IntentRecognizer::process dengan InMemoryIntentRetriever. Callback memakai Machina, EmbeddingGemma-2 Q8_0 dan cache vektor 768 dimensi selama proses. Ada 142 teks unik termasuk referensi. Tidak ada model LLM baru, retrieval Memoria, atau perubahan runtime produksi.

## Batas tanggung jawab

definitions.json memuat empat objek IntentDefinitionSet yang diparse terpisah. Generator adalah sumber konfigurasi. whole mengenali cue dan mengukur confidence ujaran. clauses menggunakan split native, cue literal, dan semantic gate bersyarat. selective dan dialogue menerima fitur numerik dan state untuk memilih act, menerima pasangan, menangani fallback, dan menerapkan aturan khusus strategi. Dialogue State memakai dasar Implicit + Open-set secara terpisah dari Selective Both. Threshold global 0,7174471013453001, minimum kandidat 0,70 dan margin 0,02 mengikuti eksperimen sebelumnya.

Python memasok teks bersih dan fase, menghitung perbandingan skor ask/give dan margin antartopik, meneruskan fitur antar-panggilan, menyatukan pasangan, memilih primary dengan skor ujaran tertinggi dan memprioritaskan konfirmasi sebelum jawaban. Hanya satu pending dan satu focus diteruskan bila unik. Pending berlaku satu balasan, focus dipertahankan jika tidak ada prediksi. Tidak ada label acuan yang diberikan ke worker. Pemisah literal dapat menghilangkan tanda baca. Fase belum digunakan sebagai bias. Cue substring dan pemilihan primary berbeda dari regex dan prior lama. Aturan ini merupakan pendekatan terhadap eksperimen, bukan reproduksi identik.

## Evaluasi

- Data terdiri dari 48 giliran sintetis dalam 12 dialog dan 33 giliran arsip di luar domain. Untuk jawaban arsip, prompt asli diputar ulang sebagai konteks saja. Riwayat direset per dialog atau pasangan arsip.
- predictions.csv membandingkan pasangan dan primary per giliran. summary.csv memuat skor per sumber dan fase. Awalan python_ menunjukkan hasil lama. Akurasi berdasarkan primary. TP, FP, FN dan micro-F1 berdasarkan himpunan pasangan act-topic. Recall kosong jika tidak ada label positif.
- Dua eksekusi model menghasilkan CSV identik sebelum dan sesudah pemindahan pemilihan act dan fallback ke aturan native. Maksimum skor per ujaran sesuai referensi dalam toleransi 0,0001. Semua metrik referensi sesuai context_summary.csv.
- Dialogue State mencapai 61/81 primary benar dan 73/81 himpunan sama dengan Python. Selective Both mencapai 45/81 primary benar dan 69/81 himpunan sama dengan Python. Enam FP tambahannya berasal dari A2, A12, A16, A18, A34 dan A36. Semua strategi masih melewatkan lima giliran dengan kombinasi ask dan give. Periksa pemisahan klausa dan penolakan nonjawaban sebelum mengubah ambang.

## Perbandingan backend Memoria

Jalankan dari root dengan BIN dan CONTEXTUS_EMBEDDING_CONFIG seperti di atas, setelah membangun ulang target contextus-native-intent.

```sh
python3 -B modules/contextus/tests/native_natural.py "$BIN"
python3 -B modules/contextus/tests/native_natural.py "$BIN" memoria
```

Mode memoria membuat MemoriaStore sementara menggunakan schema runtime_fixture.hpp dan memeriksa ketersediaan pencarian vektor. Delapan record pada pack scores diimpor satu kali, lalu digunakan bersama oleh whole dan clauses melalui MemoriaIntentRetriever. Gate trigger_only memakai aturan yang sama. Model, data, riwayat, label, dan ambang dipertahankan. Penyimpanan state dialog tetap dilakukan oleh orkestrator uji. Uji mengukur retrieval dalam satu proses, tanpa menguji pemulihan DB setelah restart.

Dalam memoria_predictions.csv, primary, pairs dan confidence berasal dari Memoria. previous_primary, previous_pairs dan inmemory_confidence berasal dari baseline native in-memory. Dalam memoria_summary.csv baris tanpa awalan memakai Memoria dan baris inmemory_ memakai InMemoryIntentRetriever. Referensi Python lama tetap tersedia di summary.csv.

Pada 81 ujaran, Memoria menaikkan micro-F1 Selective Both dari 58,49% ke 66,67% dengan 13 FP lebih sedikit. Pada Dialogue State, Memoria mengurangi 5 FP tetapi juga kehilangan 5 TP secara neto. Micro-F1 turun dari 75,51% ke 72,73%. Skor tertinggi melewati atau menyamai ambang 0,717447 pada 32 ujaran untuk Memoria dan 42 untuk in-memory. Skor tidak diasumsikan identik karena representasi dokumen dan scoring berbeda. Tidak ada kalibrasi menggunakan dataset ini.

## Kalibrasi khusus Memoria

Gunakan binary dan lingkungan yang sama dengan perbandingan backend. Urutan dari root repositori adalah

```sh
python3 -B modules/contextus/tests/memoria_scores.py "$BIN"
python3 -B modules/contextus/tests/calibrate_memoria.py "$BIN"
python3 -B modules/contextus/tests/evaluate_memoria.py "$BIN"
```

1. Memoria menyimpan delapan record intent yang sama. Simpan hasil gate whole dan clauses per ID kasus di memoria700.jsonl. Regenerasi cache jika model, referensi, teks, atau aturan ekstraksi berubah.
2. Gunakan 700 kasus untuk pencarian parameter. Hubungkan hanya 32 pasangan legacy_user dan legacy_llm dengan source yang sama. Reset state pada kasus lain. Dataset ini sebagian besar mengukur pengenalan ujaran tunggal. Angka pada memoria_calibration_summary.csv adalah hasil pada data kalibrasi.
3. Cari ambang global 0,60–0,85 dengan langkah 0,005 ditambah nilai lama. Uji margin 0–0,08 dengan langkah 0,005. Untuk Selective Both uji juga ambang kandidat 0,64–0,80 dengan langkah 0,02. Gate local tetap menggunakan ambang global seperti semula. Ranking menggunakan maksimum skor ask/give per topik. Margin adalah selisih dua topik terbaik, terpisah dari min_margin milik retriever.
4. Untuk Selective Both, margin berlaku pada kandidat generated dan local. Untuk Dialogue State, tambahkan syarat margin khusus fallback saat tidak ada pasangan langsung. Margin nol memulihkan aturan lama. Pertanyaan tertunda dan konfirmasi tetap menggunakan aturan semula.
5. Urutan pemilihan adalah micro-F1 tertinggi, FP terendah, akurasi primary tertinggi, kemudian jarak absolut terkecil ke parameter awal. File memoria_margin_profile.csv merangkum hasil terbaik untuk setiap margin. Periksa hasil simulasi terhadap native untuk konfigurasi awal dan terpilih pada setiap kasus sebelum menyimpan parameter.
6. Bekukan parameter pada memoria_calibration.json dan definisi pada memoria_calibrated_definitions.json. Jalankan pekerja C++ dan Memoria lagi pada 81 ujaran tanpa menggunakan label untuk inferensi. Periksa tidak ada kecocokan teks ternormalisasi dengan data kalibrasi, lalu bandingkan ID, riwayat, label dan confidence dengan hasil Memoria lama. Kolom atau baris original_ merujuk ke Memoria sebelum kalibrasi. Dataset natural pernah dipakai pada eksperimen sebelumnya sehingga hasilnya bukan validasi pada data yang sepenuhnya baru.

## Kombinasi dua strategi terkalibrasi

Jalankan dari root menggunakan BIN dan CONTEXTUS_EMBEDDING_CONFIG di atas.

```sh
python3 -B modules/contextus/tests/combine_memoria.py "$BIN"
```

Gunakan memoria_calibrated_definitions.json tanpa penyesuaian. Untuk setiap peristiwa, bagikan bukti whole dan clauses dari Memoria dan jalankan ulang keputusan native secara terpisah. Orkestrator Python memelihara riwayat prediksi terpisah dan memeriksa ulang kedua baseline terhadap memoria_calibrated_predictions.csv.

- state_only memakai hasil Selective Both lengkap, termasuk fallback 0,730. Aturan konfirmasi dan jawaban Dialogue State dapat mengganti hasil itu. Jalur ini tidak memakai fallback semantik Dialogue State.
- state_fallback menambahkan fallback Dialogue State (0,665 dengan margin 0,030) hanya jika seluruh hasil Selective Both kosong, sebelum aturan kontekstual. Kedua strategi menggunakan pasangan final masing-masing untuk memperbarui pending dan focus.

memoria_combined_predictions.csv berisi 324 prediksi. memoria_combined_summary.csv memisahkan sumber dan fase. Dialogue State tunggal unggul pada 81 ujaran. Pada 48 giliran sintetis, state_only mengurangi FP dari 7 ke 4 dengan kehilangan 2 TP dibanding Dialogue State. Pada arsip di luar domain, FP naik dari 1 ke 5. Dibanding state_only, state_fallback memulihkan D5.2 tetapi menambah FP pada D3.2, D3.3 dan A30. Tidak ada penggabungan yang mendeteksi kelima kasus multi-act.

## Conditional strategy selection

Jalankan `python3 -B modules/contextus/tests/conditional_memoria.py "$BIN"` dari root dengan lingkungan seperti di atas. Parameter berasal dari memoria_calibrated_definitions.json tanpa kalibrasi ulang. selector.json berisi konfigurasi TriggerOnly tambahan. Orkestrator Python memanggil Dialogue State, lalu selector native. Selective Both hanya dijalankan ketika primary adalah other, ada sinyal ask atau topik eksplisit, dan tidak ada sinyal block. State ditulis satu kali dari hasil akhir. Bukti whole dan clauses dibagikan dalam satu peristiwa sehingga jumlah pemanggilan strategi bukan ukuran penghematan embedding.

Seluruh 324 hasil pembanding diverifikasi terhadap memoria_combined_predictions.csv. conditional_summary.csv berisi metrik kelima strategi. conditional_predictions.csv mencatat keputusan selector per giliran yang dinilai, tanpa menghitung ulang prompt arsip yang dipulihkan untuk riwayat. Dari 17 pemanggilan tambahan, 13 tetap other dan empat menambahkan FP (D8.4, A11, A28 dan A54). Pada sampel ini Dialogue State tunggal mempertahankan recall yang sama dengan FP lebih rendah.

## Pemisahan unknown dan uncertain

Jalankan `python3 -B modules/contextus/tests/uncertain_memoria.py "$BIN"` dari root dengan lingkungan sebelumnya. Konfigurasi uncertain_selector.json memakai TriggerOnly. Hasil Dialogue State yang dikenali mendapat status resolved. Untuk other, syarat uncertain adalah sinyal ask atau topik, tanpa block, skor tertinggi minimal 0,680 dan selisih dua topik teratas dalam [0,010, 0,030). Selain itu statusnya unknown. Batas ini memanfaatkan parameter strategi lama dan belum dikalibrasi khusus sebagai pengklasifikasi ketidakpastian. Status routing terpisah dari label akhir. Hanya uncertain memanggil Selective Both. Orkestrator Python menghitung gap, menjalankan strategi dan memperbarui state sekali per peristiwa.

uncertain_predictions.csv mencatat 38 resolved, 35 unknown dan 8 uncertain. Delapan aktivasi berada di arsip yang seluruh labelnya other. Enam tetap other, A11 dan A28 menghasilkan false positive. D8.4 dan A54 tidak lagi memicu fallback. uncertain_summary.csv memuat lima pembanding beserta strategi baru. Semua 405 prediksi pembanding sama dengan hasil sebelumnya. Jumlah aktivasi strategi tidak mengukur biaya embedding karena bukti whole dan clauses dibagikan. Data ini tidak memiliki anotasi unknown versus uncertain yang independen.

## Tiga pendekatan untuk menyeleksi fallback

Dari root jalankan `python3 -B modules/contextus/tests/strategy_ablation.py "$BIN"` dengan konfigurasi embedding seperti di atas. File strategy_filters.json memuat gate tambahan dan konfigurasi pencarian negatif. strategy_predictions.csv mencatat keputusan per giliran, strategy_summary.csv memuat enam pembanding dan tiga varian. Semua varian mempertahankan hasil Dialogue State yang sudah diterima dan menyimpan riwayat terpisah.

- Domain Relevance Detection mensyaratkan status uncertain lama, salah satu dari tujuh substring cakupan proyek/rapat, serta petunjuk topik eksplisit. Tidak satu pun dari 81 giliran memicu fallback.
- Context-aware Uncertainty mengganti syarat uncertain lama untuk hasil other tanpa block. Syarat baru adalah confidence minimal 0,665, margin di bawah 0,030 dan topik pending atau focus berjarak kurang dari 0,030 dari topik terbaik. Lima aktivasi tidak menghasilkan pasangan tambahan. D1.4 adalah satu-satunya aktivasi dengan pasangan acuan positif.
- Negative Semantic Evidence menggunakan selector uncertain lama. Delapan panggilan menghasilkan dua kandidat. Worker Memoria kedua menguji kandidat fallback itu dengan satu contoh negatif buatan per intent melalui negative_examples native. Gunakan batas eksperimen 0,010 pada skor setelah pengurangan. Skor A11 (0,10516) dan A28 (0,05301) masih lolos. Batas ini belum dikalibrasi untuk skor setelah pengurangan.

Worker pertama mengambil bukti positif dan memverifikasi 486 prediksi pembanding. Worker kedua menggunakan kembali bukti positif dalam memori untuk aturan native dan mengisolasi basis data negatif. Python menghitung gap, mengatur pemanggilan dan menyimpan state. Jangan menafsirkan hasil seri sebagai bukti peningkatan dibanding Dialogue State. Sampel lama ini tidak menguji kemampuan varian domain menerima fallback positif.

## Kalibrasi ambang residual

Jalankan `python3 -B modules/contextus/tests/residual_memoria.py "$BIN"` dari root. Gunakan cache bukti positif memoria700.jsonl dan parameter beku sebelumnya. Semua keputusan dan pencarian negatif memakai worker native Memoria.

Pada 700 kasus, selector asli menghasilkan 11 aktivasi uncertain tanpa satu pun kandidat tambahan. Semua ambang setara pada jalur itu. Untuk eksplorasi, lewati hanya pemeriksaan uncertain saat mengumpulkan kandidat kalibrasi dari hasil Dialogue State other dan Selective Both tidak kosong. Delapan kandidat (3 benar dan 5 salah) hanya mencakup topik lead dan time. Cari ambang 0–1 dengan langkah 0,001. Utamakan micro-F1 pasangan usulan, lalu FP terendah, lalu perubahan terkecil terhadap 0,010. Nilai 0,046–0,048 seri. Pilih 0,046 dan simpan sebelum pengujian natural. Metrik delapan kandidat tidak mewakili 700 kasus.

residual_threshold.json berisi keputusan eksperimen. residual_candidates.csv dan residual_grid.csv berisi masukan dan hasil pencarian. residual_predictions.csv dan residual_summary.csv membandingkan jalur asli pada 81 ujaran menggunakan ambang lama (negative) dan alternatif (negative_proxy). Seluruh prediksi sama. Jangan gunakan pilihan eksploratif ini sebagai nilai default tanpa kandidat tambahan yang benar-benar dirutekan.

## Tiga variasi bukti negatif

Dari root, siapkan BIN dan CONTEXTUS_EMBEDDING_CONFIG sesuai petunjuk build integrasi. Bangun ulang target contextus-native-intent terlebih dahulu.

```sh
cmake --build "$BUILD_DIR" --target contextus-native-intent
export CONTEXTUS_TEST_VECTOR_CACHE=1
python3 -B modules/contextus/tests/negative_topics.py "$BIN"
python3 -B modules/contextus/tests/negative_trials.py "$BIN"
```

Cache opsional di worker menyimpan vektor berdasarkan teks masukan model yang sudah diberi prompt, selama satu proses dan satu model. Ini menghindari inferensi berulang saat Memoria mengurangi skor per record. Jangan gunakan waktu eksekusi ini sebagai estimasi latensi produksi.

Pembanding negative_proxy memakai ambang residual 0,046 dan satu contoh negatif buatan per intent. Seluruh varian memakai database sementara sendiri, skor positif yang sama dan state terpisah. Kolom residual hanya merekam skor yang lolos gate (nilai nol untuk usulan tertolak bukan skor mentah). Riwayat prompt arsip yang diperlukan diputar ulang tanpa menambah jumlah kasus.

- early menghitung residual ujaran utuh sebelum open-set. Pasangan yang gagal ambang 0,046 dikeluarkan dari ranking ujaran dan klausa serta diblokir pada aturan keputusan langsung dan fallback. Skor positif asli yang lolos tetap digunakan. Aturan konfirmasi dan jawaban kontekstual tetap dapat aktif. Tidak ada penyaringan residual kedua di akhir.
- hard mengganti satu contoh negatif per intent dengan ujaran other tanpa pasangan berlabel dengan skor positif tertinggi untuk intent itu di 700 kasus. Contoh yang sama dapat dipilih oleh lebih dari satu intent. Ambang dan posisi akhir tetap.
- per_topic memakai contoh negatif awal dan threshold native per record menurut topik. Kalibrasi mencakup semua pasangan yang diusulkan Selective Both pada 700 kasus tanpa persyaratan uncertain. Ini sampel pengganti karena selector asli tidak menghasilkan usulan pada 700 kasus. Minimum lima kandidat benar dan lima salah per topik, lainnya memakai 0,046. Optimasi memakai micro-F1 per topik, lalu FP paling sedikit dan selisih terkecil dari 0,046, dengan langkah 0,001 dari 0 hingga 1. Angka fitted_f1 hanya berlaku pada kandidat kalibrasi.

negative_topics.json menyimpan parameter dan contoh. negative_topic_candidates.csv berisi skor kandidat kalibrasi. negative_trials_summary.csv dan negative_trials_predictions.csv berisi hasil 81 giliran. Gate dan retrieval dijalankan oleh Consilium dan Memoria. Orkestrator Python meneruskan bukti dan mengelola state.
