# Catatan penutup eksperimen pengenalan intent Contextus

20 Desember 2026 · Eksperimen dijeda setelah E32

**E25 menjadi kandidat awal jika integrasi dilanjutkan.** E25 mempertahankan keputusan E18 dan memulihkan kandidat yang disepakati E3 dan E5 hanya jika kemiripan positif melebihi kemiripan negatif. Pada E32, E25 menghasilkan 29 false positive lebih sedikit daripada E22 Agreement dengan selisih micro-F1 sekitar 0,81 poin persentase. E25 memakai satu contoh negatif per intent dan tidak memerlukan classifier pemulihan tambahan.

Pilihan ini masih berupa rekomendasi. Eksperimen fusion berjalan di lapisan pengujian Contextus. Kode produksi `intent_recognizer` tetap utuh dan belum ada perubahan konfigurasi default.

## Cara membaca hasil

Native Consilium memakai backend Memoria dan EmbeddingGemma 768 dimensi. Pelatihan dan kalibrasi memakai 700 kasus dengan enam fold terkelompok. E0 merupakan baseline Dialogue State yang sebelumnya dikalibrasi pada data tersebut. State dialog tetap berasal dari E0. Label menggabungkan tindakan `ask` atau `give` dengan topik `code`, `lead`, `place`, atau `time`. Ujaran di luar cakupan diberi label `other`.

Akurasi menghitung intent utama yang benar per ujaran. Precision, recall dan micro-F1 menghitung pasangan tindakan dan topik di seluruh ujaran. FP dan FN adalah jumlah pasangan salah terima dan terlewat. Persentase dibulatkan dari hitungan asli. Bandingkan jumlah FP hanya dalam dataset yang sama.

## Hasil utama pada E32

[Dataset E32](benchmark32.json) berisi 800 ujaran dari 200 dialog sintetis empat giliran. Ada 400 input, 400 output, 320 ujaran di luar cakupan, 120 ujaran multi-intent dan 600 pasangan positif. Model dan ambang dibekukan sebelum evaluasi. Pemeriksaan duplikasi teks mencakup data pengembangan dan kedua set evaluasi lama.

| Metode | Akurasi | Precision | Recall | Micro-F1 | FP | FN |
|---|---:|---:|---:|---:|---:|---:|
| E0 | 59,00% | 69,39% | 68,00% | 68,69% | 180 | 192 |
| E5 | 68,50% | 76,24% | 74,33% | 75,27% | 139 | 154 |
| Negative | 68,63% | 76,38% | 73,83% | 75,08% | 137 | 157 |
| E9a | 66,75% | 77,67% | 67,83% | 72,42% | 117 | 193 |
| E17 | 64,00% | 78,60% | 60,00% | 68,05% | 98 | 240 |
| E18 | 65,38% | 78,72% | 63,50% | 70,30% | 103 | 219 |
| E22 Agreement | 67,38% | 76,01% | 75,00% | 75,50% | 142 | 150 |
| E24 | 66,38% | 78,08% | 67,67% | 72,50% | 114 | 194 |
| E25 | 68,50% | 79,00% | 70,83% | 74,69% | 113 | 175 |
| E27 | 67,63% | 77,74% | 72,17% | 74,85% | 124 | 167 |
| E28 | 66,75% | 78,75% | 67,33% | 72,60% | 109 | 196 |
| E29 | 68,00% | 79,13% | 69,50% | 74,00% | 110 | 183 |
| E30 | 68,38% | 78,85% | 70,83% | 74,63% | 114 | 175 |
| E31a median | 67,13% | 77,62% | 71,67% | 74,52% | 124 | 170 |
| E31b rata-rata | 67,75% | 78,08% | 71,83% | 74,83% | 121 | 169 |
| E31c berbobot | 68,13% | 78,61% | 71,67% | 74,98% | 117 | 170 |

E22 Agreement memperoleh micro-F1 dan recall tertinggi. E17 paling sedikit menghasilkan FP, tetapi melewatkan 240 pasangan. E29 memperoleh precision tertinggi. Negative Evidence mencatat akurasi tertinggi dengan 549 dari 800 intent utama benar, hanya satu lebih banyak daripada E25.

## Perbandingan micro-F1 antarset

| Metode | Lama, 105 ujaran | E20, 48 ujaran | E32, 800 ujaran |
|---|---:|---:|---:|
| E0 | 81,82% | 72,09% | 68,69% |
| E18 | 84,30% | 71,64% | 70,30% |
| E22 Agreement | 84,80% | 74,07% | 75,50% |
| E24 | 86,18% | 77,33% | 72,50% |
| E25 | 85,25% | 78,87% | 74,69% |
| E29 | 85,25% | 75,36% | 74,00% |
| E30 | 86,18% | 78,87% | 74,63% |
| E31c berbobot | 86,18% | 76,06% | 74,98% |

Set lama menggabungkan 81 kasus regresi dengan 24 ujaran sintetis. [E20](cross.txt) menambahkan 48 ujaran sintetis lintas domain. Kedua set ini dipakai berulang kali selama pengembangan. E32 memakai 20 pola dialog dengan 10 variasi tiap pola. Hasilnya memberi gambaran tentang perpindahan domain, tetapi belum cukup untuk memperkirakan akurasi percakapan pengguna nyata.

## Temuan yang perlu diingat

- **E0–E11.** E9a menggabungkan regresi logistik untuk topik dengan pemeringkatan berpasangan untuk tindakan. Pada dua set lama, seluruh pasangan benar tersedia di Top-5. Temuan retrieval ini hanya berlaku untuk kedua set tersebut.
- **E12–E19.** Ambang per pasangan E17 menekan FP dengan mengorbankan recall. E18 menggabungkan ambang global, topik, dan pasangan berdasarkan jumlah contoh serta kestabilan bootstrap. E18 menjadi dasar pemulihan berikutnya.
- **E20–E26.** E22 Agreement menambahkan kandidat yang ditolak E18 tetapi diterima E3 dan E5. E25 menyaring tambahan tersebut. Pada dua set lama, E25 memulihkan lima pasangan benar tanpa FP tambahan. Pada E32, dari 108 usulan di 104 ujaran, E25 menerima 44 pasangan benar dan 10 salah. Precision pemulihannya turun menjadi 81,48%.
- **E27–E32.** E30 melonggarkan ambang negatif jika skor E24 minimal 0,90. Pada E32, hasilnya satu FP tambahan tanpa kenaikan TP dibandingkan E25. E31c memberi bobot 50/25/25 untuk tiga contoh negatif. Dibandingkan E25, E31c menambah lima TP dan empat FP dengan kenaikan micro-F1 sekitar 0,29 poin. Selisih kecil ini belum cukup untuk memilih metode yang lebih kompleks.

## Jika eksperimen dilanjutkan

Mulai dengan E33 untuk mengelompokkan kesalahan retrieval, tindakan, topik, penolakan, dan pemilihan intent utama. E34 dapat mengukur batas performa jika pemilihan dari kandidat yang tersedia selalu benar. E35 dapat menguji kontribusi tiap kelompok fitur. Ketiganya belum dijalankan. Pertahankan E32 sebagai set regresi dan gunakan percakapan independen untuk menilai perubahan baru.

## Berkas rujukan

- [Metode dan reproduksi](README.md) dan [konfigurasi model yang dibekukan](general_models.json)
- [Metrik 105 kasus dan E20](prior_general_summary.csv), [prediksi](prior_general_predictions.csv), [audit kandidat](prior_general_candidates.csv)
- [Metrik E32](E32_general_summary.csv), [prediksi](E32_general_predictions.csv), [audit kandidat](E32_general_candidates.csv)
