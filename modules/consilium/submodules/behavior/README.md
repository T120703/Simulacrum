# Seleksi perilaku tanpa LLM

Build dari akar repositori dengan CONSILIUM_BUILD_TESTS aktif.

```sh
cmake -S . -B build
cmake --build build --target consilium_expression_tests -j3
./build/modules/consilium/submodules/behavior/consilium_expression_tests
```

Jalur ekspresi pada Simulacrum::Consilium::Behavior dipanggil setelah pemilihan intensi.
Pemanggil menyediakan MemoriaStore terbuka yang hidup selama sesi, satu
Session per percakapan, konfigurasi config/consilium/behavior/expression_dimensions.json
dan registry config/persona/traits.json. Lihat simulation.cpp untuk contoh
impor ke direktori sementara dan pengaitan Supports.

1. Kirim stimulus sekali ke Persona. Ambil satu snapshot setelahnya.
2. Isi Context dengan kueri, bahasa, tag, topik, intent, tujuan dan dua
   kemiripan terhadap giliran terkirim sebelumnya dalam rentang 0–1.
3. Panggil preview(snapshot, context). Simpan Plan sebagai nilai baca saja.
   response adalah contoh asli Memoria. guidance, expressed dan dimensi
   opening/main/closing merupakan arahan untuk realisasi berikutnya.
   Primary kosong menandakan tidak ada pasangan yang lolos.
4. Panggil commit(plan, phase) hanya setelah pengiriman. Gunakan fase
   terakhir yang terkirim untuk stream parsial. Abaikan rencana batal.
   Akses Session secara serial dan buat sesi baru saat Persona direset.

Pencarian default leksikal. Gunakan lexical_only=false dengan adapter
embedding aktif untuk pencarian vektor. Seluruh sektor aktif dibaca setiap
preview agar aturan kompatibilitas dan ID bisa diperiksa. Untuk katalog
besar biaya ini perlu diukur. Temperatur nol memilih skor tertinggi.
Temperatur positif memakai softmax dengan seed dan nomor giliran.

Retensi memakai waktu snapshot Persona dan satu langkah per commit. Bobot
waktu 0,35 untuk teks dan 0,9 untuk suara. Jeda minimal 120 detik menghapus
sisa ekspresi. Fase utama dan penutup disampel pada 0,75 dan 1,5 detik.
Tag serious dan urgent_danger mematikan teasing, sarcasm dan playfulness.
urgent_danger juga mengabaikan ekspresi sebelumnya. Penetapan tag dan
stimulus dilakukan oleh pemanggil. Coordinator belum memanggil sesi otomatis.

## Simulator percakapan interaktif

Dari akar proyek, aktifkan adapter Machina dan backend llama.cpp.

```sh
cmake -S . -B build -DMACHINA_ENABLE_LLAMA_CPP=ON -DMEMORIA_BUILD_EMBEDDING_ADAPTERS=ON
cmake --build build --target lam-simulator -j2
./build/modules/consilium/submodules/behavior/lam-simulator --self-test
./build/modules/consilium/submodules/behavior/lam-simulator 8787
```

Buka http://127.0.0.1:8787/ di browser lokal. Argumen kedua opsional
mengganti konfigurasi model config/embedding.machina.json. Gunakan model
EmbeddingGemma dengan berkas GGUF yang tersedia lokal. Model dipakai
untuk embedding saja. Uji mandiri menggunakan dua pesan tanpa tag dan
satu pesan darurat. Ekspektasi ranking dikalibrasi untuk model bawaan.

Simulator memuat katalog contoh Lam dan experiments/persona/conversation/catalog.json
ke Memoria sementara. Server melayani satu percakapan bersama untuk semua
tab. Riwayat disimpan di RAM hingga reset atau proses berhenti. Klik giliran
lama untuk memeriksa keputusan. Pesan berikutnya selalu melanjutkan giliran
terbaru. Preset mengisi masukan. Pilih Netral untuk menghapus tag dan impuls,
lalu tulis pesan sendiri. Mode suara hanya mengubah retensi ekspresi.

Pencarian memakai satu embedding SearchResult untuk kedua template tanpa
fallback leksikal. Kontinuitas memakai kosinus embedding SentenceSimilarity
antarpesan pengguna, dibatasi ke 0–1. Tag situasi yang cocok bisa menaikkan
relevansi menjadi 1. Relevansi akhir juga mencakup perluasan Supports.
Nilai semantik 0 pada giliran pertama berarti belum ada pembanding.
Konteks, emosi, dan jeda waktu simulasi ditentukan oleh pengguna. Setiap
giliran menambahkan jeda lalu stimulus tunggal dan 500 ms untuk gerak PAD.
Respons adalah kutipan exemplar. Secondary memengaruhi rencana ekspresi
dan arahan, tanpa menyunting teks. Reset sebelum membandingkan dua
percobaan dengan kondisi awal yang sama.

## M6 — Motivasi sebelum seleksi

[Motivation](drives.hpp) dan [dinamika drive](drives.cpp) bekerja sebelum penjadwalan spontan. `Session::preview` dan `Session::commit` tetap bertanggung jawab atas ekspresi sesudah pemilihan intensi. Pergantian sesi Speaker tidak mereset motivasi.

Setiap interval dengan target tetap menggunakan `x(t) = target + (x(0) - target) × 2^(-t/h)`. Waktu paruh `h` dan durasi `t` memakai satuan yang sama. Nilai dibatasi pada rentang 0–1 setelah setiap kejadian. Profil awal memasok target curiosity dan warmth saat membuka agen. Nilai awal curiosity dan social sama dengan target masing-masing, sedangkan rest mulai dari nol. Nilai rest tinggi berarti kebutuhan beristirahat lebih besar.

| Drive | Saat proses hidup | Kejadian unik | Setelah proses mati |
|---|---|---|---|
| curiosity | Menuju trait curiosity, paruh 2 jam | +0,10 per catatan eksplisit baru dan −0,20 per laporan explore terverifikasi | Tetap |
| social | Menuju trait warmth, paruh 6 jam | −0,15 per episode lengkap | Pulih maksimal 6 jam per jeda |
| rest | Menuju 1 selama generasi Thinking, paruh 30 menit. Menuju 0 selebihnya, paruh 1 jam | Tidak ada | Turun menuju 0 sepanjang jeda, paruh 1 jam |

Waktu monoton menghitung interval aktif dan diam dalam proses. Jam dinding hanya menentukan jeda saat dibuka kembali. Jam mundur tidak mengurangi cap waktu tersimpan. Integrasi terjadi saat evaluasi, perubahan status inferensi, penerimaan kejadian dan penghentian normal worker. Tidak ada polling per detik. Seed hanya mengatur urutan kejadian simulasi.

SQLite menyimpan nilai dan waktu pada tabel `snapshot`, serta kunci unik jenis dan ID pada `applied`. Keduanya diperbarui dalam satu transaksi. Tidak ada teks percakapan atau isi catatan di kedua tabel. Daftar ID bertambah seiring kejadian. Belum ada kebijakan penghapusan ID.

Uji dari akar repositori.

```sh
cmake --build build --target consilium_drive_tests agent-drive-tests -j2
build/modules/consilium/submodules/behavior/consilium_drive_tests
ctest --test-dir build -R '^(consilium_drive_tests|agent-drives)$' --output-on-failure
```

### Contoh kalibrasi simulasi M6

Skenario uji memakai curiosity 0,60 dan warmth 0,75. Data dibulatkan empat desimal. Kejadian catatan dan percakapan sengaja dikirim dua kali dengan ID yang sama.

| Tahap | curiosity | social | rest |
|---|---:|---:|---:|
| Inisialisasi | 0,6000 | 0,7500 | 0,0000 |
| Catatan baru dan satu percakapan lengkap | 0,7000 | 0,6000 | 0,0000 |
| Recall kosong | 0,7000 | 0,6000 | 0,0000 |
| Laporan eksplorasi terverifikasi | 0,5000 | 0,6000 | 0,0000 |
| Setelah 2 jam aktif | 0,5500 | 0,6309 | 0,9375 |
| Setelah 1 jam diam | 0,5646 | 0,6439 | 0,4688 |
| Setelah restart dengan jeda 12 jam | 0,5646 | 0,6970 | 0,0001 |

Simulasi terpisah dengan seed 606 menghasilkan 96 interval dalam 24 jam. Perbandingan pada setiap batas interval untuk evaluasi tiap 10, 60 dan 900 detik memberi selisih absolut maksimum 1,48388 × 10⁻¹⁴ pada build Release RK3588.

## M7 — Objek motivasi dan Hybrid Drives

[Objects](objects.hpp) dan [implementasinya](objects.cpp) menyimpan proyeksi objek motivasi tanpa menyalin isi catatan Memoria maupun teks usulan privat. Registry disimpan pada tabel `object_registry` dalam `behavior/drives.sqlite` yang sama dengan drive global M6.

- Setiap catatan `explicit-user-note` yang layak diproyeksikan menjadi `Object` dengan ID stabil: `topic/<fnv1a64>` untuk catatan berawalan `[topik]` atau `note/<fnv1a64>` dari teks ternormalisasi (huruf kecil dan spasi tunggal). Duplikasi pada ID yang sama tidak membentuk baris baru. Bukti baru pada kunci `topic/` yang sama menggantikan generasi bukti sebelumnya dan membuka kembali objek tanpa duplikat.
- Hubungan drive–objek memakai `affinity` (`curiosity=1`, `social=0,5`) dan `fulfilled` lokal per drive. Catatan yang terhubung ke episode percakapan lengkap mendapat `fulfilled["social"]=1`. Penyelesaian laporan `explore` terverifikasi menandai `fulfilled["curiosity"]=1`, menutup pertanyaan lokal, meningkatkan `habituation = reports / (reports + 1)`, dan mencatat `peer` bila dua objek digabungkan.
- Skor lokal memakai `salience × (1 − habituation) × (curiosity × affinity_c × need_c + social × affinity_s × (1 − fulfilled_s))`, dengan `salience=1` bila objek memiliki pertanyaan terbuka atau usulan `desire` privat yang tervalidasi, dan `0,5` selainnya. `hybrid()` tetap menghormati `Drives::postpone()`, memilih `Rest` bila tidak ada objek layak, dan mempromosikan aktivitas menjadi `Explore` bila kandidat teratas memiliki pertanyaan atau `desire` aktif.
- Saat sinkronisasi atau restart, referensi Memoria yang terhapus, berubah versi, atau berubah sidik jari ditandai `blocked`. Objek menjadi dorman setelah 24 jam dan tidak terbuka kembali akibat jam dinding mundur. Batas retensi 256 objek hanya menggusur objek dorman atau tertutup yang tidak sedang di-pin oleh agenda terbuka; sumber yang pernah tergusur dicatat pada namespace `applied` 3 agar tidak muncul kembali, sedangkan sumber baru yang tertahan saat seluruh 256 slot masih aktif tidak diklaim permanen sampai slot tersedia.

Uji dari akar repositori.

```sh
cmake --build build --target consilium_expression agent-object-tests -j3
ctest --test-dir build -R '^agent-objects$' --repeat until-fail:10 --output-on-failure
```
