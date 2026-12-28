# Factorized Intent Recognition v0.1

Eksperimen terpisah dari runtime produksi. Dari root repositori dengan BUILD_DIR dan BIN sesuai petunjuk build di ../native/README.md, jalankan

```sh
cmake --build "$BUILD_DIR" --target contextus-native-intent
export CONTEXTUS_EMBEDDING_CONFIG="$PWD/config/embedding.machina.json"
export CONTEXTUS_TEST_VECTOR_CACHE=1
python3 -B modules/contextus/tests/factor_checks.py "$BIN"
python3 -B modules/contextus/tests/factorized.py "$BIN"
python3 -B modules/contextus/tests/factor_report.py "$BIN"
```

## Metode

- P0 menjalankan Dialogue State terkalibrasi. Skrip memverifikasi primary dan pasangan terhadap 81 prediksi Memoria sebelumnya.
- P1 memakai topik dan operator. P2 juga mewajibkan requested untuk ask/request dan available untuk inform. Confirm mengikuti tanda tanya pada ujaran. Prohibit, none dan kombinasi yang gagal tidak menerbitkan intent P2. Label other berarti himpunan hasil kosong.
- P3 menerapkan aturan answer dan confirm dari Dialogue State lama pada hasil P2, dengan state tersendiri. Validasi dapat mengganti hasil P2. P3 memakai gate pemicu tanpa retrieval tambahan.
- Tiga lane depth 0 memanggil Memoria di sektor terpisah. Adapter uji menambahkan instruksi sebagai awalan teks kueri Classification, memilih kecocokan teratas, lalu enrich memasok state ke gate komposisi depth 1. Setiap nilai faktor memakai satu prototipe. Tidak ada kalibrasi ambang khusus faktor. P1 dan P2 memakai satu proses dekomposisi bersama untuk mengisolasi dampak aturan komposisi. Primary memakai pasangan pertama sesuai urutan klausa.
- definitions.json berisi konfigurasi benchmark dan peta instructions untuk adapter uji. Peta itu dikeluarkan sebelum parsing konfigurasi Intentio. events.jsonl merekam skor native dan jumlah panggilan model. Kolom p1 dan p2 di units berasal dari derived intent dengan skor aturan 1. Nilai tersebut bukan probabilitas.
- Holdout sintetis 16 giliran dalam empat dialog dibuat sebelum inferensi dan diperiksa terhadap teks 700 kasus dan 81 regresi. Kolom TSV berurutan topic, operator, information, primary, text. Akurasi faktor memakai kecocokan tepat seluruh nilai unik per ujaran. Hanya holdout memiliki label faktor eksplisit. Sampel kecil ini belum membuktikan generalisasi.
- timings.csv berisi waktu wall clock dan panggilan model tanpa cache hit per giliran yang dinilai. Prompt arsip yang dipulihkan hanya untuk riwayat. P0 dan jalur tiga lane berbagi model dan cache. Waktu validasi diukur saat replay terpisah. Jangan tafsirkan pengukuran bersama sebagai biaya P1 terisolasi. Tidak ada pengukuran RAM per tahap pada percobaan ini.

## P4 — Tiga metode soft composition

Dari root dengan BIN dan variabel lingkungan yang sama, bangun ulang contextus-native-intent lalu jalankan

```sh
python3 -B modules/contextus/tests/soft_scores.py "$BIN"
python3 -B modules/contextus/tests/soft_composition.py "$BIN"
```

Adapter uji mengikuti top_k per lane. Tahap sebelumnya tetap memakai 1, sedangkan P4 mengambil lima nilai per lane dari Memoria. Soft_scores memeriksa kesamaan pemenang, skor dan keputusan P1 serta P2 dengan events.jsonl. Dataset, instruksi, model, prototipe dan pemisah klausa tetap. Semua metode berbagi hasil retrieval. Tidak ada pelatihan dari 81 atau 16 ujaran.

Untuk setiap klausa, Python menghitung skor untuk lima topik (termasuk none) dan empat operator yang boleh membentuk intent. Ask dan request memakai requested. Inform memakai available. Confirm mengikuti tanda tanya pada ujaran seperti P2. None menang sebagai other. Prohibit, restricted, unknown dan uncertain tidak membentuk intent positif dan tidak memveto kandidat lain. Konfigurasi aritmetika dan geometrik memakai bobot topik 0,4, operator 0,3 dan status 0,3. Minimum memakai nilai terkecil tanpa bobot. Saat skor seri, gunakan rata-rata aritmetika berbobot lalu urutan label dan operator. Nilai similarity mentah bukan probabilitas terkalibrasi.

Gate native menerima pemenang valid dengan skor minimal 0,70. Kolom stage berakhiran _raw menunjukkan hasil sebelum Dialogue State. Versi tanpa akhiran menjalankan validasi P3 dengan riwayat terpisah. P0–P3 diverifikasi per ujaran. Primary mengikuti klausa pertama yang diterima. Lihat soft_scores.jsonl untuk bukti retrieval, soft_gate.json untuk keputusan native, soft_units.csv untuk skor pemenang, soft_predictions.csv untuk prediksi akhir dan soft_summary.csv untuk metrik. Holdout 16 ujaran sudah pernah dipakai pada evaluasi P0–P3.
