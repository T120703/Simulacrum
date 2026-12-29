# Roadmap implementasi Simulacrum Agent hingga desain v0.9 dan integrasi M9

**Status per 29 Desember 2026** — M0–M8 selesai (v0.9 tervalidasi pada RK3588 dengan bantuan sinkron pada M4). M9 lulus pengujian lokal dan skenario utama dengan API Gemini. Perbaikan pembatalan intensi saat generasi Speaker gagal sudah terverifikasi. Nomor v0.1–v0.9 merujuk pada desain yang dibahas, bukan versi perangkat lunak yang sudah dirilis.

**Target akhir** — Satu agen memiliki Speaker semiotonom dan Thinking yang dapat bekerja saat pengguna diam. Consilium mengatur agenda, interupsi, dan kelanjutan topik lintas restart. Behavior menghubungkan kebutuhan global dengan objek motivasi berbasis pengalaman. Thinking memilih dan mengembangkan fokus dalam batas aktivitas yang diberikan.

## Titik awal

| Komponen | Kemampuan yang dapat digunakan |
|---|---|
| [Aplikasi agen](apps/agent/README.md) | CLI interaktif dan satu pertanyaan, riwayat sesi hingga enam pasangan pesan melalui Contextus, inferensi Machina. Integrasi Persona, Memoria, Consilium dan bantuan Thinking sinkron aktif. |
| [Contextus Runtime](modules/contextus/include/contextus/runtime.hpp) | Perakitan konteks input dan setelah output, sesi intent, integrasi Memoria. Periksa batas transaksi saat streaming dan pembatalan. |
| [Persona](modules/persona/include/persona/persona.hpp) | Snapshot trait, emosi positif dan negatif, vigilance, serta stimulus. Pemulihan dinamika lintas restart perlu kontrak tersendiri. |
| [Behavior](modules/consilium/submodules/behavior/README.md) | Seleksi ekspresi sesudah pemilihan intensi. Session menggunakan preview dan commit sesuai fase yang terkirim. Motivasi sebelum seleksi merupakan pekerjaan baru. |
| [Voluntas](modules/consilium/submodules/voluntas) | Agenda memori dan SQLite, horizon sesi atau persisten, seleksi, direktif pause/resume/revise/cancel, serta revisi. Uji cakupannya sebelum menambah penyimpanan atau status baru. |

## Batas keputusan

- **Disepakati** — Dua konteks independen, satu identitas dan keadaan bersama. Intentio dan Speaker dapat memicu bantuan melalui Consilium. Speaker dan Thinking menggunakan fungsi internal. Thinking dapat beraktivitas spontan, membentuk keinginan, berganti fokus, dan melanjutkan topik setelah interupsi.
- **Disepakati** — Behavior mengelola drive dinamis dan hubungan banyak-ke-banyak dengan objek motivasi. Memoria menyimpan bukti pengalaman. Consilium memilih jenis aktivitas dan kandidat objek. Thinking memilih fokus atau mengusulkan kombinasi objek. Voluntas mengelola intensi yang diterima.
- **Perlu persetujuan sebelum implementasi terkait** — Kontrak publik baru, algoritma, formula, jenis drive, bobot, ambang, kebijakan komunikasi proaktif, dan skema persistensi. Contoh angka dalam diskusi hanya bahan simulasi.
- **Di luar v0.9** — Keputusan mengenai arsitektur hubungan interpersonal, eksekusi eksternal melalui Nexus, dan integrasi suara TTS. Objek pengguna dapat diuji tanpa menetapkan model relasi baru.

## Urutan implementasi

M0–M8 mencakup desain v0.9. M9 melanjutkan integrasi antarmuka dan backend inferensi. Setiap tahap menghasilkan demonstrasi yang dapat diuji sebelum tahap berikutnya. Pertahankan jalur CLI yang sudah bekerja selama integrasi.

### [x] M0 — Verifikasi kontrak dan perangkat

[Laporan M0 dan bukti pengujian](apps/agent/m0/README.md) — 13 tes lulus, dua putaran RK3588. Untuk M1, tangani konfigurasi intent v5, kepemilikan MemoriaStore dan konfirmasi pengiriman parsial.

- Petakan aliran satu percakapan dari aplikasi ke Contextus, Intentio, Behavior, Voluntas, Memoria, Persona, dan Machina. Tetapkan satu pemilik untuk setiap perubahan keadaan.
- Ukur pada RK3588 dengan Qwen3 lokal. Catat RAM puncak, waktu token pertama, pergantian sesi, pembatalan, dan bentuk keluaran fungsi saat streaming. Bandingkan satu sesi dengan dua sesi logis yang bergantian.
- Periksa kompatibilitas konfigurasi lama dengan loader aktif. Catat perubahan antarmuka yang diperlukan untuk persetujuan arsitek.

**Lulus jika** hasil uji dasar dapat diulang, batas backend tercatat, dan strategi pemisahan teks publik dari panggilan internal sudah dibuktikan. Jika backend tidak memisahkan keluaran, uji penampungan dan validasi lengkap sebelum teks ditampilkan.

### [x] M1 — Integrasi satu percakapan dengan keadaan bersama (v0.1)

[Implementasi dan pengujian M1](apps/agent/README.md) — Satu store, satu Coordinator dan dua profil Contextus. Lulus 16 tes terpilih, termasuk replay 66 contoh intent dan dua tes render terminal. Uji Qwen3 dua proses mengembalikan NILA47 dari satu catatan eksplisit. Database uji memuat dua episode dan satu fakta. Batas fase parsial masih berdasarkan kalimat. Thinking baru disusun sebagai konteks.

- Inisialisasi satu Persona, MemoriaStore, dan Consilium untuk agen. Pisahkan riwayat, sesi intent, dan sesi ekspresi per percakapan.
- Susun profil Contextus untuk Speaker dan Thinking. Tetapkan sumber, anggaran, urutan prioritas, dan informasi yang boleh tampil pada masing-masing profil.
- Hubungkan recall, pengenalan intent, seleksi intensi, lalu preview ekspresi. Terapkan stimulus sekali per kejadian. Commit ekspresi sesuai fase yang terkirim. Simpan pengalaman tervalidasi dengan sumbernya.

**Lulus jika** percakapan biasa dapat memakai memori relevan, konteks internal tidak bocor, dan pembatalan atau pengiriman parsial tidak menggandakan pengalaman maupun stimulus.

### [x] M2 — Dua siklus dan kesinambungan aktivitas (v0.1–v0.3)

[Implementasi dan pengujian M2](apps/agent/README.md) — Dua siklus berbagi Machina secara bergantian. Agenda Voluntas menyimpan checkpoint di RAM. Uji RK3588 mengonfirmasi pembatalan untuk sapaan, penangguhan A saat B terpilih, dan pemulihan A dari checkpoint tanpa KV persisten. Tes M2 lulus 20 kali berurutan dan 17 tes regresi terpilih lulus.

- Jalankan Speaker berdasarkan peristiwa komunikasi. Bangunkan Thinking melalui agenda, peristiwa, atau waktu evaluasi berikutnya. Saat tidak ada pekerjaan, izinkan istirahat tanpa inferensi berulang.
- Gunakan Voluntas untuk memilih aktivitas. Bedakan pelepasan NPU dari penangguhan topik. Simpan tujuan, fokus, hasil sementara, pertanyaan terbuka, referensi memori, dan anggaran tersisa.
- Uji menggunakan aktivitas terjadwal sebelum motivasi spontan tersedia.

**Lulus jika** sapaan tidak menghilangkan fokus, tugas mendesak dapat menyela aktivitas A, dan Consilium dapat melanjutkan A setelah tugas B selesai walau KV cache dibuang.

### [x] M3 — Pemulihan lintas restart (v0.4)

Verifikasi [M3](apps/agent/README.md#m3) mencakup restart normal, SIGKILL, perubahan waktu, Persona, Memoria dan pemilihan prioritas.

- Gunakan agenda SQLite untuk intensi persisten. Petakan data checkpoint yang belum tercakup. Bedakan waktu dinding dari durasi aktif. Tangani jam mundur dan jeda panjang.
- Setelah startup, pulihkan keadaan yang didukung, periksa referensi Memoria, lalu evaluasi waktu, Persona, relevansi tujuan, dan prioritas. Pilih lanjut, susun ulang konteks, tunda, atau tutup.
- Catat identitas operasi dan hasilnya agar restart tidak mengulangi efek yang sudah terjadi.

**Lulus jika** restart normal dan penghentian mendadak dapat diuji dengan jam terkendali. Topik kedaluwarsa atau kehilangan bukti tidak dilanjutkan secara otomatis. Waktu mati tidak menghasilkan pengalaman fiktif.

### [x] M4 — Routing hybrid dan fungsi internal (v0.5–v0.6)

[Implementasi dan verifikasi M4](apps/agent/README.md#m4) mencakup routing sinkron, recall dan report_result. Bantuan asinkron menunggu kebijakan hasil terlambat. Fungsi yang mengubah keadaan menunggu pengujian tersendiri.

- Dukung jawaban langsung, bantuan yang dipicu Intentio, serta permintaan bantuan dari Speaker. Korelasikan hasil dengan sesi, giliran, permintaan, dan revisi percakapan.
- Mulai dari bantuan yang ditunggu Speaker. Tambahkan tugas asinkron dan latar belakang setelah kebijakan hasil terlambat disepakati.
- Jalankan siklus Thinking melalui Contextus, Machina, validasi fungsi, eksekusi, dan checkpoint. Orkestrator memeriksa skema. Consilium memeriksa izin, prioritas, anggaran dan status aktivitas. Modul pemilik memvalidasi perubahan.
- Mulai dengan recall dan laporan hasil. Tambahkan usulan memori, stimulus, intensi, dan komunikasi setelah pengujian masing-masing.

**Lulus jika** kedua jalur bantuan menghasilkan satu tugas untuk tujuan identik. Uji panggilan rusak, fungsi terlarang, timeout, interupsi, hasil usang, dan batas iterasi. Tidak ada JSON internal yang tampil di chat.

### [x] M5 — Aktivitas spontan dan pemilihan fokus (v0.7)

[Implementasi dan verifikasi M5](apps/agent/README.md#m5) — Behavior memilih aktivitas setelah 60 detik hening. Dua catatan sintetis menghasilkan topik baru pada RK3588. Interupsi, restart, batas kandidat dan istirahat diuji dengan jam terkendali. Usulan komunikasi tetap privat.

- Behavior mengevaluasi kesiapan aktivitas dari snapshot Persona, bukti Memoria, agenda dan sumber daya. Sediakan pilihan istirahat.
- Consilium menentukan jenis aktivitas, kandidat memori dan batas eksplorasi. Thinking memilih fokus, menelusuri asosiasi, mengusulkan pergeseran fokus atau keinginan, lalu melaporkan hasil.
- Bedakan pengalaman aktual, inferensi, dan imajinasi. Ajukan komunikasi melalui Consilium sesuai izin dan waktu yang disepakati.

**Lulus jika** saat pengguna diam, agen dapat mengeksplorasi dua memori, membentuk topik baru, lalu beristirahat tanpa wajib berbicara. Fokus dapat dipulihkan setelah interupsi.

### [x] M6 — Drive global dinamis dalam Behavior (v0.8)

[Integrasi M6](apps/agent/README.md#m6) dan [simulasi Behavior](modules/consilium/submodules/behavior/README.md#contoh-kalibrasi-simulasi-m6) — 22 tes terpilih lulus. Simulasi 24 jam dengan seed 606 mencakup tiga frekuensi evaluasi. Uji pemulihan memeriksa setiap drive, jam mundur dan deduplikasi lintas restart.

- Pisahkan evaluasi motivasi sebelum seleksi intensi dari ekspresi sesudah seleksi. Simulasikan dahulu curiosity, social, dan rest sebagai usulan kelompok uji awal.
- Kalibrasi pengaruh trait, emosi, durasi aktif, waktu berlalu, stimulus unik, dan pemenuhan yang terverifikasi. Hindari menghitung pengaruh trait yang sama dua kali melalui emosi.
- Simpan keadaan drive dan waktu pembaruan. Uji aturan pemulihan berbeda untuk setiap drive dengan jam dan seed terkendali.

**Lulus jika** nilai tetap terbatas, hasil konsisten pada berbagai frekuensi evaluasi, stimulus duplikat tidak menumpuk, dan recall kosong tidak dianggap memenuhi kebutuhan.

### [x] M7 — Objek motivasi dan Hybrid Drives (v0.9)

[Integrasi M7](apps/agent/README.md#m7) dan [registry objek Behavior](modules/consilium/submodules/behavior/README.md#m7--objek-motivasi-dan-hybrid-drives) — 23 tes terpilih lulus dan `agent-objects` lulus 10 kali berturut-turut pada build Release RK3588 dengan generator terkontrol. Mencakup pemeringkatan multi-drive, pemenuhan lokal independen, pengaktifan ulang bukti baru tanpa duplikat, kombinasi dua objek, validasi usulan `desire` privat, dormansi 24 jam, jam mundur, batas retensi 256 dengan pin, idempotensi replay, dan pemblokiran `stale_object` lintas restart. Tidak ada inferensi NPU baru pada M7.

- Bentuk kandidat dari pengalaman baru, asosiasi beberapa memori, atau usulan Thinking. Validasi bukti, gabungkan duplikasi, dan pertahankan ID stabil.
- Simpan hubungan drive–objek beserta affinity dan pemenuhan lokal. Kelola salience, habituation, pertanyaan terbuka dan referensi aktivitas tanpa menyalin isi Memoria.
- Behavior memilih jenis aktivitas dan kandidat berdasarkan kebutuhan global serta lokal. Thinking memilih atau menggabungkan objek. Consilium memvalidasi fokus dan menilai keinginan sebelum diteruskan ke Voluntas.
- Pulihkan registry saat restart. Evaluasi objek dorman, perubahan bukti, referensi terhapus dan batas retensi.

**Lulus jika** satu drive dapat mengarah ke beberapa objek dan satu objek dapat memenuhi beberapa drive. Penyelesaian topik A tidak menutup B. Bukti baru dapat mengaktifkan kembali A tanpa membuat duplikat. Drive tanpa objek tetap dapat memicu eksplorasi atau istirahat.

### [x] M8 — Validasi akhir pada RK3588

[Laporan validasi M8](apps/agent/README.md#m8--validasi-akhir-pada-rk3588) — 24/24 tes terpilih lulus, `agent-m8` deterministik lulus 10/10, dan uji perangkat nyata `agent-m8-tests --live` lulus penuh pada RK3588 (Qwen3-4B W4A8, seed 42). Seluruh 5 skenario lulus termasuk sesi panjang 8 giliran (sesudah perbaikan konsistensi amplop riwayat `assistant` di [routing.cpp](apps/agent/routing.cpp)), abort Thinking 124,3 ms (lebih cepat dari M0 152,5 ms), 0 panggilan inferensi dan 0,62 ms CPU saat diam 5 detik, pertumbuhan agenda linear tanpa baris terbuka (16 baris, 49,15 KiB), serta RSS stabil (+2,9 MiB sepanjang S5, puncak 3741,7 MiB vs 3377,1 MiB pada M0 karena konteks agen penuh dan SQLite). Tidak ada kebocoran konteks, pengulangan efek, atau komunikasi proaktif tanpa izin.

Uji satu skenario lengkap dengan penyimpanan terisolasi.

1. Pengguna menceritakan proyek yang menyisakan dua pertanyaan. Memoria menyimpan pengalaman dan Behavior membentuk objek terkait.
2. Saat pengguna diam, Thinking memilih fokus A. Sapaan ditangani Speaker. Pertanyaan kompleks memicu bantuan melalui Consilium dan checkpoint A.
3. Hentikan aplikasi dan hidupkan kembali. Saat bukti masih relevan, lanjutkan A. Ulangi dengan bukti berubah dan pastikan keputusan ikut berubah.
4. Selesaikan satu pertanyaan. Verifikasi pemenuhan lokal, perubahan drive global, dan kelangsungan pertanyaan kedua.
5. Jalankan sesi panjang. Bandingkan RAM, latensi Speaker, waktu tunggu Thinking, pertumbuhan agenda dan penggunaan NPU saat diam terhadap M0.

**Selesai jika** seluruh skenario lulus, anggaran perangkat yang disepakati pada M0 terpenuhi, dan tidak ada kebocoran konteks, pengulangan efek, atau komunikasi proaktif tanpa izin.

### [x] M9 — Integrasi Chat UI dan backend OpenAI-compatible API

**Status per 29 Desember 2026** — Build Release berhasil. Seluruh 12 tes `agent-*` termasuk `agent-chat-ui` dan `agent-m8` lulus. Tes `machina_openai_api_tests` lulus dengan server HTTP lokal setelah akses socket localhost diizinkan. Kedua kelompok tes ini menguji UI dan transport secara terpisah.

- [x] **Chat UI** — [Jembatan UI](apps/agent/ui_bridge.hpp) menyinkronkan percakapan publik (F1), Thinking dan Consilium (F2), serta Behavior dan Drives (F3). Bilah status dan `/status` menampilkan ringkasan aktivitas. [Tes PTY](apps/agent/test_chat_ui.cpp) memeriksa pemisahan respons publik, isi checkpoint privat, dan teks mentah Memoria.
- [x] **Backend Machina** — [openai_api](modules/machina/src/backends/openai_api/) mendukung Chat Completions dengan dan tanpa streaming SSE. [Tes transport lokal](modules/machina/tests/test_machina_openai_api.cpp) mencakup validasi konfigurasi, konversi `tool_calls` ke amplop internal, pembatalan kooperatif, dan penanganan galat HTTP.
- [x] **Pemilihan model** — Agen memakai [konfigurasi API](config/llm.api.machina.json) secara bawaan dengan `GEMINI_API_KEY` dari lingkungan atau `.env`. Jalur lokal RK3588 tetap tersedia melalui argumen `config/llm.machina.json` atau `SIMULACRUM_AGENT_MODEL`. Lihat [panduan agen](apps/agent/README.md).
- [x] **Validasi menyeluruh pada 29 Desember 2026** — Google Gemini `gemini-3.5-flash-lite` melalui API OpenAI-compatible, streaming SSE, suhu 0,35, tanpa pengiriman seed. Uji memakai penyimpanan terisolasi dan data sintetis. Setelah pencatatan lewat CLI dan restart, Chat UI di terminal semu menjawab tepat `NILA47` saat ditanya kode proyek. Pesan masuk ketika Thinking aktif pada langkah 0/2. Setelah jawaban Speaker, tugas selesai 2/2 dengan dua ID operasi berbeda. Pertanyaan perbandingan menghasilkan satu operasi `report_result` di agenda bantuan dan jawaban publik. Penanda fokus privat, amplop JSON dan tag fungsi tidak muncul dalam keluaran UI setelah perintah. SQLite berisi tiga episode dan satu fakta untuk tiga giliran sukses. Aplikasi keluar dengan kode 0.
- [x] **Pembatalan intensi CLI (29 Desember 2026)** — Saat generasi Speaker gagal, [CLI satu pertanyaan](apps/agent/main.cpp) mengonfirmasi pembatalan sebelum meneruskan galat. [Tes regresi agent-cli-failure](apps/agent/test_cli_failure.py) mereproduksi status `Pending` sebelum perbaikan dan memverifikasi `Cancelled` setelah dua kegagalan di proses terpisah. Seluruh 14 tes terpilih (13 agen dan satu backend) lulus pada build Release. Uji ulang dengan DNS diblokir lalu permintaan yang sama ke Gemini pada penyimpanan terisolasi yang sama menghasilkan satu balasan `Cancelled`, satu `Completed`, nol intensi `Pending`, satu episode dan satu fakta. Entri lama tidak dimigrasikan.

## Verifikasi dan pelaporan

Dari akar repositori, gunakan build yang sudah dikonfigurasi. Periksa daftar tes sebelum menjalankan subset agar target yang dinonaktifkan tidak dianggap lulus.

```sh
cmake --build build --target simulacrum-agent agent-history-tests
ctest --test-dir build -N
ctest --test-dir build -R '^agent-history$' --output-on-failure
```

Untuk setiap tahap, kompilasi juga target modul yang berubah dan jalankan tes terkait. Pisahkan hasil simulasi deterministik dari inferensi perangkat nyata. Catat konfigurasi model, seed, waktu uji, metrik, tes yang dilewati, penyimpangan kontrak, dan masalah terbuka. Tandai tahap selesai hanya setelah bukti kelulusan tersedia.
