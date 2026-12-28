# Evaluasi percakapan layanan

43 ujaran baru ditulis oleh asisten untuk pengujian ini, dengan tema layanan
teknis. Ujaran bersifat naturalistik dan sintetis. Tidak ada rekaman percakapan
manusia atau keluaran LLM independen. Label ditetapkan saat penulisan sebelum
inferensi. Semua ujaran dinilai sebagai input agar pengaruh fase tetap sama.

Label utama untuk ujaran multi-intent adalah pasangan terakhir dalam daftar
anotasi. Label other berarti di luar cakupan empat topik proyek yang dipakai
pengenal, termasuk contoh layanan dengan kosakata serupa. Pergeseran domain
ini memengaruhi hasil. Tidak ada penyetelan ambang menggunakan set baru.

Jalankan dari root

```sh
python3 -B modules/contextus/tests/natural_eval.py
```

Untuk membentuk skor pada set yang berubah, gunakan benchmark binary dengan
CONTEXTUS_EMBEDDING_CONFIG seperti pada dokumentasi benchmark700, lalu berikan
path binary sebagai argumen. Skor tersimpan menggunakan EmbeddingGemma-2
Q8_0. Ambang open-set 0.7174318441 diambil dari fold referensi lama.
Prediksi dan metrik dihitung oleh kebijakan yang sama seperti benchmark700.
