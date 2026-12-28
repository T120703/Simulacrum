# Learned Evidence Fusion v0.1

[Catatan penutup E0–E32 dan rekomendasi](CATATAN_EKSPERIMEN.md)

Dari root gunakan BIN untuk path absolut target contextus-native-intent yang dibangun dengan Memoria dan Machina. Perlukan NumPy, compiler C++17 dan nlohmann/json.

```sh
export CONTEXTUS_EMBEDDING_CONFIG="$PWD/config/embedding.machina.json"
export CONTEXTUS_TEST_VECTOR_CACHE=1 OPENBLAS_NUM_THREADS=1
cd modules/contextus/tests
c++ -O2 -std=c++17 -I../../../build/_deps/json-src/single_include fusion_score.cpp -o /tmp/fusion-score
python3 -B fusion_data.py "$BIN"
python3 -B evidence_fusion.py "$BIN" /tmp/fusion-score
```

Data pengembangan memakai seluruh delapan skor sebelum seleksi dari memoria700.jsonl. Skor eval.jsonl diambil ulang oleh Memoria. Hanya 32 pasangan legacy membawa state selama pelatihan. State berasal dari E0 yang dibekukan, termasuk saat inferensi. E0 sendiri pernah dikalibrasi pada 700 kasus sehingga skor validasi silang internal hanya untuk pemilihan parameter. Set baru terdiri dari enam dialog sintetis buatan asisten. Tidak ada pelatihan pada set regresi atau set baru.

E1 menghitung recall primary untuk label selain other dan recall pasangan untuk seluruh label act-topic. E2 memakai 15 fitur, E3 menambah 6 interaksi. Tidak memakai identitas topik sebagai bobot kelas. Logistic regression dilatih dengan Newton dan penalti L2 satu pada fitur standar. Bobot JSON telah dikonversi ke satuan fitur asli. Enam fold bawaan memisahkan keluarga templat dan mengelompokkan pasangan percakapan. Pemilihan K dan ambang terima memakai micro-F1 prediksi lintas fold, lalu FP dan K terkecil. Batas review tertinggi yang mempertahankan 95% pasangan positif dalam Top-K memakai langkah 0,01. Review adalah proporsi ujaran yang memiliki setidaknya satu kandidat uncertain. Tidak ada fallback lanjutan. ECE dihitung pada kandidat Top-K dalam sepuluh interval seragam.

C++ menghitung fitur, ranking retrieval, sigmoid dan keputusan independen. Python mengatur replay, state, pemilihan primary tertinggi dan evaluasi. Semua keputusan masih eksperimental tanpa emission. Scorer menerima JSON lines dengan whole, units, phase, keys, baseline serta pending dan focus opsional. Tanpa argumen ia mengekspor fitur. Dengan path models.json ia menghasilkan scores dan status. Kolom us mengukur ekstraksi dan scoring kedua model bersama termasuk penyusunan objek hasil, tanpa retrieval atau serialisasi. RSS yang dicetak mencakup worker replay.

## Tiga eksperimen terpisah

Setelah langkah di atas, jalankan dari direktori tests dengan variabel yang sama.

```sh
python3 -B fusion_negative.py "$BIN"
python3 -B fusion_trials.py "$BIN" /tmp/fusion-score
```

Ketiga varian memakai fitur dasar E3, retrieval positif yang dibekukan, state E0 dan prosedur pemilihan Top-K dan threshold yang sama. E3 memakai bobot lama. Evaluasi hanya menghitung keputusan accept. Review disamakan dengan ambang accept untuk model baru.

- E4 mengalikan P(topik) dengan P(act | topik). Model topik dilatih sekali per topik per ujaran dengan maksimum fitur kedua act pada indeks 0,1,3,4,5,8,9,11,12,13,14 (mulai dari nol). Model act dilatih pada kandidat yang topiknya benar.
- E5 memakai regresi logistik atas selisih fitur dua arah antara pasangan benar dan salah dalam ujaran yang sama. Setiap kandidat juga dibandingkan dengan opsi kosong agar ujaran tanpa intent ikut melatih model. Skor inferensi adalah probabilitas mengungguli opsi kosong.
- Negative memakai delapan contoh NEGATIVES dari strategy_ablation.py dalam indeks Memoria terpisah. Dua fitur tambahannya adalah kemiripan negatif ujaran utuh dan selisih kemiripan positif dengan negatif. Tidak ada perubahan pada urutan retrieval.

trial_models.json berisi bobot dan ambang. trial_predictions.csv memuat prediksi per ujaran. trial_summary.csv melaporkan akurasi primary dan metrik pasangan. Combined menggabungkan hitungan 81 dan 24 kasus. E4 memperoleh micro-F1 gabungan tertinggi, sedangkan E5 dan Negative menghasilkan FP paling sedikit. Set kecil sintetis dan penggunaan berulang set regresi membatasi kesimpulan generalisasi.

## Kombinasi E6, E7 dan E8

Setelah menjalankan trial di atas dengan scorer yang dikompilasi ulang, jalankan dari tests dengan variabel yang sama.

```sh
python3 -B fusion_trials.py "$BIN" /tmp/fusion-score combo
```

E6 menambahkan skor negatif dan residual pada E4. Model topik mengambil maksimum tiap fitur tambahan dari kedua act. E7 menerapkan ranking berpasangan pada kedua tahap E4, antartopik per ujaran lalu antar-act untuk tiap topik yang benar saat pelatihan. Kedua tahap memiliki opsi kosong seperti E5. E8 memakai ranking E7 dan fitur negatif E6. Skor akhir adalah produk kedua skor sigmoid, tanpa asumsi bahwa produk ini terkalibrasi sebagai probabilitas. Ambang dan K dipilih secara independen per kombinasi.

Skor positif dan negatif memakai cache Consilium dengan Memoria. Replay keputusan E0 menggunakan worker native. Seluruh 525 prediksi pembanding diverifikasi terhadap trial_predictions.csv. combo_models.json menyimpan bobot, combo_summary.csv menyimpan metrik, combo_predictions.csv memuat semua prediksi dan combo_changes.csv membandingkan kasus yang berubah dari E4 ke E8. Pada 105 kasus, E8 mencapai micro-F1 84,13% dan E4 83,46%. Selisih bersih hanya satu FP dari 8 kasus dengan perubahan prediksi. Evaluasi berulang pada data sama belum membuktikan keunggulan di percakapan lain.

## E9, E10 dan E11

Kompilasi ulang scorer sesuai petunjuk awal, lalu dari tests setelah combo jalankan perintah berikut.

```sh
python3 -B fusion_trials.py "$BIN" /tmp/fusion-score next
```

Acuannya E8. E9a memakai regresi logistik untuk topik dan ranking pairwise untuk act. E9b membaliknya. Keduanya tetap memakai fitur negatif. E10 memakai skor produk E7 tanpa bukti negatif dan beralih ke E8 hanya untuk skor kandidat antara 0,30 dan 0,70 (pusat 0,5 dengan toleransi 0,2 yang ditetapkan sebelum pengujian). Skor retrieval negatif tersedia di cache untuk semua kasus, sehingga ini hanya menguji seleksi saat scoring. E11 mengganti perkalian E8 dengan regresi logistik atas skor topik, skor act dan produknya. Pelatihan komposisi memakai prediksi lintas fold di dalam setiap split pelatihan luar. Pemilihan ambang tetap memakai enam fold pada 700 kasus.

next_models.json menyimpan parameter. next_summary.csv dan next_predictions.csv mencakup 12 metode dengan pemeriksaan 840 prediksi lama. E9a memperbaiki D3.2 dan D10.4 tetapi kehilangan ask_lead di N1.3 dibanding E8. Micro-F1 gabungan naik dari 84,13% menjadi 84,80% sementara micro-F1 pada 24 kasus sintetis turun dari 88,89% menjadi 85,71%. Evaluasi ulang pada set yang sama tidak membuktikan generalisasi.

## E12, E13 dan E14

Kompilasi ulang scorer sesuai petunjuk awal. Setelah eksperimen next, jalankan dari tests dengan lingkungan yang sama.

```sh
python3 -B fusion_trials.py "$BIN" /tmp/fusion-score variants
```

Ketiga varian memakai E9a sebagai acuan. E12 melatih ulang kedua model tanpa dua fitur negatif (21 fitur act dan 11 fitur topik). Cache negatif tetap dibaca untuk perbandingan sehingga hasil ini tidak mengukur penghematan retrieval. E13 mempertahankan K E9a dan memilih ambang per topik dari 0,01 hingga 0,99 pada prediksi lintas fold 700 kasus. Prioritasnya F1 pasangan dalam topik, lalu FP minimum dan ambang tertinggi. thresholds menggantikan accept global. E14 mempertahankan penerimaan E9a dan melatih ranker logistik dari selisih fitur 223 pasangan intent utama dan intent benar lainnya pada 211 ujaran pengembangan. C++ menghitung skor dan Python memilih skor tertinggi di antara kandidat diterima.

variants_models.json memuat parameter, variants_summary.csv memuat metrik dan variants_predictions.csv memuat prediksi. Seluruh 1.260 prediksi terdahulu diverifikasi. E13 mengurangi FP dari 6 menjadi 5 dan TP dari 53 menjadi 52. E14 mengubah empat pilihan utama dari sembilan ujaran multi-intent. D10.4 dan D11.1 membaik, D2.1 dan N2.1 memburuk. Himpunan intent E14 identik dengan E9a pada seluruh 105 kasus.

## E15, E16 dan E17

Setelah eksperimen variants, kompilasi ulang scorer sesuai petunjuk awal. Jalankan dari tests dengan lingkungan yang sama.

```sh
python3 -B fusion_trials.py "$BIN" /tmp/fusion-score calibration
```

Ketiganya mempertahankan bobot E9a dan Top-5. E15 memakai rata-rata ambang global dan ambang E13 dengan bobot sama yang ditetapkan sebelum evaluasi. E16 menggunakan pemrograman dinamis pada grid 0,01–0,99 per topik. Untuk setiap jumlah TP dipertahankan solusi dengan FP minimum, lalu jarak terkecil ke ambang global. Micro-F1 gabungan dimaksimalkan dengan TP minimal dan FP maksimal sesuai E9a pada prediksi lintas fold 700 kasus. E9a memberi 724 TP dan 66 FP, E16 memberi 725 TP dan 58 FP. Batas itu hanya berlaku saat kalibrasi. E17 mengoptimalkan F1 masing-masing pasangan act dan topik menggunakan aturan E13. Ambang khusus dalam thresholds menggantikan accept global.

calibration_models.json memuat parameter, calibration_summary.csv memuat metrik dan calibration_predictions.csv memuat 1.890 prediksi termasuk 1.575 pembanding yang diverifikasi. Pada 105 kasus evaluasi, E17 mencatat precision 92,59% dengan 4 FP dan 16 FN. E9a tetap unggul dalam micro-F1 (84,80%, 6 FP dan 13 FN). Kedua set evaluasi telah digunakan berulang kali.

## E18, E19 dan E20

Setelah calibration, gunakan variabel dan scorer yang sama dari tests.

```sh
python3 -B fusion_cross.py "$BIN"
python3 -B fusion_stability.py "$BIN" /tmp/fusion-score
```

E18 dan E19 mempertahankan bobot dan Top-5 E9a. Bootstrap 1.000 kali (seed 19018) pada prediksi lintas fold 700 kasus menyatukan 32 pasangan legacy. Sampel lain diperlakukan independen. Model dasar tidak dilatih ulang per bootstrap. bootstrap.csv memuat interval persentil 95% ambang optimal. E18 menarik ambang lokal ke induknya dari global ke topik lalu pasangan. Bobot lokal adalah n/(n+50)/(1+(sd/0,15)^2) dengan n jumlah label positif dan sd simpangan baku ambang bootstrap. Konstanta heuristik. E19 memilih ambang per topik dengan persentil 2,5 F1 bootstrap tertinggi, kemudian FP minimum dan ambang tertinggi. Kolom robust untuk pasangan hanya diagnostik.

E20 mengevaluasi semua model tanpa kalibrasi ulang. cross.txt (SHA256 f073a273714ad849a680e0fef8925b2a2f38267d5bae4318ef98c50b8829fb0d) disusun dan dilabeli asisten sebelum prediksi. Empat domain masing-masing tiga dialog empat giliran, urut kampus, kegiatan komunitas, produksi film, logistik. Kode kegiatan, penanggung jawab, waktu dan tempat kegiatan memakai label lama. Percakapan nonkegiatan diberi other. Label pertama adalah primary. Pengecekan duplikasi teks ternormalisasi terhadap 700 dan 105 kasus lama. cross.jsonl dan cross_negative.jsonl berasal dari retrieval baru Memoria.

stability_models.json, stability_summary.csv dan stability_predictions.csv memisahkan hasil 105 kasus lama (combined) dari E20. Semua 1.890 prediksi sebelumnya direproduksi. E20 memuat 19 ujaran other dan 41 pasangan positif, seluruhnya dalam Top-5. E18 menghasilkan 24 TP dan 2 FP. E19 identik dengan E13 pada 153 ujaran. Set sintetis kecil ini tidak cukup untuk memperkirakan kinerja produksi.

## E21, E22 dan E23

Setelah eksperimen stability, kompilasi ulang fusion_score.cpp sesuai petunjuk awal. Dari tests dengan lingkungan dan BIN yang sama jalankan

```sh
python3 -B fusion_transfer.py "$BIN" /tmp/fusion-score
```

transfer_models.json menyimpan parameter. transfer_summary.csv dan transfer_predictions.csv mencakup combined (105 kasus) dan E20 (48 kasus). Perbandingan menggunakan kembali skor retrieval native Memoria dan replay E0. Semua 3.060 prediksi sebelumnya diperiksa. Kedua dataset sudah pernah dievaluasi. Tidak ada klaim generalisasi pada data baru.

E21 dan E22 menggunakan v = skor E18 dibagi ambang pasangan. E21 mensyaratkan v minimal 1, rasio terhadap v terbaik minimal 0,35 dan selisih maksimal 4 di Top-5. E22 mempertahankan seluruh penerimaan E18 dan menambahkan kandidat bila E3 dan E5 sama-sama menerima serta v memenuhi batas bawah. Parameter dipilih lewat micro-F1 lalu FP minimum pada prediksi lintas fold 700 kasus. E22 memilih batas 1, sehingga pemulihan tidak aktif. Dua pemeriksaan tambahan setelah melihat hasil awal dilabeli E22_active (minimal satu tambahan di data pengembangan, batas 0,98) dan E22_agree (tanpa batas v). E3 dan E5 memakai sumber fitur yang sama, sehingga kesepakatannya bukan bukti independen secara statistik.

E23 melatih ulang arsitektur E9a dengan menghapus pengaruh kemiripan absolut, penanda topik literal, keputusan E0 dan interaksi terkait lewat kolom nol. Margin, ranking, residual, cue act, fase dan state tetap dipakai. Ini uji pengurangan ketergantungan domain, tanpa jaminan invariansi. Top-K dan ambang dipilih ulang pada data pengembangan.

## E24, E25 dan E26

Setelah transfer, kompilasi ulang scorer sesuai petunjuk awal. Dari tests dengan lingkungan dan BIN yang sama jalankan

```sh
python3 -B fusion_recovery.py "$BIN" /tmp/fusion-score
```

E18 dipertahankan. Setiap filter diuji sendiri hanya pada kandidat Top-5 yang ditolak E18 dan diterima E3 serta E5. Pada pengembangan, sembilan kandidat tersebut semuanya salah. E24 karena itu melatih regresi logistik pada 2.720 kandidat Top-5 yang ditolak E18 berdasarkan skor lintas fold, termasuk 53 positif. Ambang 0,06 dipilih dengan F1 pada seluruh kandidat ditolak menggunakan enam fold yang sama. F1 filter 0,0552 pada populasi luas ini menunjukkan kelemahan pemisahannya. Ambang E18 sudah memakai seluruh data pengembangan, sehingga skor internal hanya diagnostik. E25 mensyaratkan kemiripan positif ujaran utuh lebih besar dari kemiripan contoh negatif untuk pasangan yang sama. E26 memakai fitur compatible yang memerlukan penanda topik dan act pada unit klausa yang sama. Tidak adanya penanda ask ditafsirkan give.

recovery_models.json menyimpan parameter, recovery_candidates.csv merinci 18 usulan, recovery_predictions.csv memuat semua prediksi dan recovery_summary.csv merangkum dua set terpisah. Seluruh 3.825 prediksi pembanding identik. E24 memulihkan 2 TP tanpa FP tambahan pada 105 kasus dan 5 TP dengan 3 FP tambahan pada E20. E25 memulihkan total 5 TP tanpa FP tambahan. E26 memulihkan 2 TP dengan 7 FP tambahan. Dataset evaluasi sudah berulang kali digunakan dan hasil belum divalidasi pada data independen.

## E27, E28 dan E29

Setelah eksperimen recovery, kompilasi ulang scorer sesuai petunjuk awal. Dari tests dengan lingkungan dan BIN yang sama jalankan

```sh
python3 -B fusion_multi.py "$BIN"
python3 -B fusion_recovery.py "$BIN" /tmp/fusion-score filters
```

E18 tetap dipertahankan. Filter hanya memeriksa selisih himpunan E22 Agreement dan E18. E27 menerima residual lebih dari −0,02 (toleransi eksploratif yang tidak dikalibrasi). E28 mensyaratkan skor E24 minimal 0,06 dan residual positif. E29 mensyaratkan kemiripan positif melebihi maksimum tiga kemiripan negatif. Dua contoh tambahan per intent disusun manual dan diambil melalui dua indeks Memoria terpisah hanya untuk ujaran yang memiliki kandidat recovery. multi_negative.json menyimpan contoh tambahan dan skor. Skor awal dan model dari eksperimen recovery tetap dibekukan. Dataset dan beberapa residual sudah dilihat sebelumnya sehingga eksperimen ini eksploratif.

filters_models.json menyimpan konfigurasi. filters_summary.csv, filters_predictions.csv dan filters_candidates.csv memuat metrik, prediksi dan audit usulan. Seluruh 4.284 prediksi sebelumnya direproduksi. Dibandingkan E25, E27 menambah satu TP dan dua FP, E28 identik di seluruh 153 ujaran, dan E29 kehilangan dua TP pada E20 tanpa mengurangi FP. Penggunaan maksimum membuat E29 hanya dapat memperketat keputusan E25.

## E30, E31 dan E32

Kompilasi ulang scorer sesuai petunjuk awal, lalu jalankan dari tests setelah eksperimen filters.

```sh
python3 -B fusion_benchmark.py
python3 -B fusion_benchmark.py "$BIN" pos
python3 -B fusion_benchmark.py "$BIN" neg
python3 -B fusion_general.py "$BIN" /tmp/fusion-score prior
python3 -B fusion_general.py "$BIN" /tmp/fusion-score E32
python3 -B verify_general.py prior E32
```

E30 menerima usulan E22 dengan residual positif atau dengan skor E24 minimal 0,90 dan residual lebih dari −0,02. E31 membandingkan skor positif dengan median, rata-rata atau rata-rata berbobot 50/25/25 ketiga skor negatif. Contoh asli mendapat bobot 50%. Setiap varian berdiri sendiri. Parameter eksploratif ditentukan setelah eksperimen lama dan sebelum evaluasi E32. Skor E24 bukan probabilitas terkalibrasi.

E32 adalah benchmark sintetis terpisah dari 700 kasus pengembangan, 105 kasus lama, dan 48 ujaran E20. SHA256 benchmark32.json 8d300b6e418da8aed69dbc7ea36747f7ee80f1b53bfd3694ac482aba16667ca5. Generator memeriksa duplikasi teks ternormalisasi. Terdapat 20 pola dialog × 10 variasi × 4 giliran, 400 input dan 400 output, 320 other dan 120 ujaran multi-intent. Empat topik tetap sama. Label pertama adalah primary. Pola berulang dan jawaban sintetis membatasi generalisasi. EmbeddingGemma dan Memoria mengambil skor baru untuk seluruh ujaran, dengan dua kelompok contoh negatif tambahan hanya pada ujaran yang diusulkan E22. Model, contoh negatif dan ambang dibekukan tanpa pelatihan ulang.

general_models.json menyimpan konfigurasi. Berkas prior_general_* (combined dan E20) dan E32_general_* memisahkan metrik, prediksi individual, dan audit kandidat. Verifikasi mencakup 4.743 prediksi lama, konsistensi scorer C++ dengan NumPy serta penghitungan ulang metrik dan penerimaan dari CSV.

E32 menghasilkan 108 usulan pada 104 ujaran, termasuk 69 benar dan 39 salah. E22 Agreement memperoleh micro-F1 tertinggi 75,50% (142 FP). Di antara varian baru E31 berbobot tertinggi 74,98% (117 FP), dibanding E25 74,69% (113 FP). E30 menambahkan satu FP terhadap E25 tanpa tambahan TP. E25 menambah 44 TP dan 10 FP terhadap E18 pada E32, berbeda dari nol FP tambahan pada dua set lama.
