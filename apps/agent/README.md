# Simulacrum Agent

Jalankan dari akar repositori. Konfigurasi bawaan memakai Qwen3 pada NPU RK3588
dan memerlukan akses ke perangkat DRM. Jalur model relatif terhadap direktori kerja.

```sh
cmake -S . -B build -DMACHINA_ENABLE_OPEN_RKNPU2=ON
cmake --build build --target simulacrum-agent agent-history-tests agent-conversation-tests agent-delivery-tests agent-thinking-tests agent-temporal-tests agent-routing-tests agent-spontaneous-tests agent-drive-tests consilium_drive_tests -j3
ctest --test-dir build -R '^agent-' --output-on-failure
./build/apps/agent/simulacrum-agent
```

Gunakan `/clear` untuk menghapus riwayat sesi dan `/quit` untuk keluar.
Untuk satu pertanyaan tanpa antarmuka terminal, jalankan

```sh
./build/apps/agent/simulacrum-agent config/llm.machina.json "Berapa 2+2?"
```

Argumen pertama dapat menunjuk konfigurasi LLM Machina lain dengan
`context_length` eksplisit. Berkas ini terpisah dari konfigurasi agen lama.
Contextus memilih hingga enam pasangan pesan terakhir yang muat dalam anggaran
konteks. Aplikasi memperkirakan biaya pesan dari panjang byte dan membatasi
jawaban hingga 512 token. Riwayat untuk prompt aktif terpisah dari episode persisten.

## M1 — Percakapan dengan memori lokal

Jalankan dari akar proyek. Setiap pengguna lokal perlu direktori tersendiri.
Default `data/lam/agent-m1/` dipisahkan dari database lama dan diabaikan Git.
Gunakan `SIMULACRUM_AGENT_STORAGE` untuk memilih direktori lain. Gunakan satu
proses pada satu direktori. Database berisi percakapan dalam bentuk terbaca.

Contoh pengujian lintas proses dengan data sementara

```sh
export SIMULACRUM_AGENT_STORAGE="$(mktemp -d)"
./build/apps/agent/simulacrum-agent config/llm.machina.json 'Catat: kode proyek anggrek adalah NILA47'
./build/apps/agent/simulacrum-agent config/llm.machina.json 'Apa kode proyek anggrek? Jawab hanya kodenya.'
```

- Respons lengkap yang dikonfirmasi menghasilkan satu episode berisi input dan jawaban. Episode tidak masuk recall. Pesan dalam enam pasangan riwayat aktif masih dapat muncul selama sesi.
- Hanya awalan eksplisit seperti `Catat:`, `Ingat:`, `Ingat bahwa ...`, `Tolong ingat ini:` dan `Remember that ...` yang menghasilkan catatan pencarian. Catatan mereferensikan episode dan ID kejadian. Recall leksikal dibatasi pada empat catatan yang sesuai.
- `/clear` membuka sesi percakapan baru dan mereset riwayat, status intent lokal serta sesi ekspresi. Persona dan catatan persisten tetap ada. Perintah ini tidak menghapus arsip.
- Sapaan tunggal yang dikenali sebagai chat.chitchat memberi satu stimulus ringan. Profil Lam dan besaran stimulus ada di [settings.json](../../config/agent-m1/settings.json).
- ChatCLI memanggil callback setelah render dan setelah thread generasi selesai. Satu ID kejadian hanya dapat diselesaikan sekali. Tanpa teks, ekspresi tidak di-commit. Untuk keluaran parsial, fase Opening berlangsung hingga teks kalimat berikutnya dimulai, lalu Main. Closing memerlukan hasil lengkap. Batas kalimat merupakan perkiraan karena model tidak menyediakan marker fase. Keluaran terpotong atau dibatalkan tidak disimpan sebagai episode.
- Dua penulisan episode dan catatan belum membentuk satu transaksi lintas sektor. Kegagalan penulisan dilaporkan. Pemulihan M3 hanya mencakup aktivitas Thinking.

### Integrasi dan konfigurasi

[Conversation](conversation.cpp) memiliki satu MemoriaStore, Persona dan Coordinator.
Saat store behavior kosong, katalog Lam serta hubungan Supports diimpor sekali.
Coordinator memanggil Intentio satu kali per input. Voluntas memilih satu Reply,
termasuk fallback ketika tidak ada emisi. Behavior menggunakan snapshot Persona
dan store yang sama untuk preview. Profil Thinking memuat tujuan, intent, input
dan catatan dengan anggaran 4096. Profil Speaker menyediakan hingga 1024 dari
anggaran percakapan untuk catatan dan arahan gaya. Riwayat menggunakan sisa
anggaran. Anggaran ini memakai estimasi byte konservatif. Hanya ChatInput
Speaker yang dikirim ke Machina. Pada M1, Thinking belum menjalankan inferensi.

Konfigurasi [intent](../../config/agent-m1/intents.json) menggabungkan dua katalog
v5 ke dua lane leksikal schema 1. Contoh, peran, ambang, enrichment, dan guard
alat dipertahankan. Pemisahan klausa berlaku pada kedua lane. Kalibrasi embedding,
clause attention, multi-question dan include_full_text v5 tidak memiliki pemetaan
identik pada jalur ini. Pengenalan intent tidak memberikan izin eksekusi alat.
Kedua runtime M1 menggunakan blok machina. Default memilih runtime.cognitive_exp
sequential. load_mode dan lazy_mode lama tidak diterapkan oleh loader aktif.

Tes terminal memerlukan util-linux script pada Linux. Dua tes menjalankan ChatCLI
dalam pseudo-terminal dengan pengiriman lengkap dan interupsi setelah render.

### Verifikasi 25 Desember 2026

Build Release RK3588 berhasil. Sebanyak 16 tes CTest terpilih lulus.
Uji migrasi mencakup 66 contoh dari 19 intent v5 dan guard workspace.
Dua contoh dengan konektor lalu memerlukan pola klausa tambahan untuk
task.delegate dan task.plan. Ini belum mengukur kesetaraan skor pada teks baru.

Uji Qwen3 pada direktori sementara yang sama menggunakan dua proses CLI.
Proses kedua menjawab NILA47. Pemeriksaan read-only memory_main.sqlite
menemukan 2 episode active_deep, 1 fact active, dan 7 entri behavior.
Tes integrasi memakai count_by_sector untuk menghitung episode karena
list_sector memfilter status active dan active_deep_count belum menghitung
status active_deep pada implementasi Memoria saat ini.

## M2 — Speaker dan Thinking

Jalankan CLI interaktif dari akar proyek. Contoh perintah untuk menjadwalkan
tugas, memeriksa progres, berbicara, lalu menyisipkan pekerjaan mendesak.

```text
/after 5 proyek anggrek
/agenda
halo
/urgent ringkasan jadwal hari ini
/agenda
```

| Perintah | Perilaku |
|---|---|
| `/think topik` | Tambah aktivitas biasa yang langsung memenuhi syarat. |
| `/after detik topik` | Jadwalkan pekerjaan dalam 0–86400 detik. Voluntas menentukan waktu bangun. |
| `/urgent topik` | Tambah aktivitas dengan urgensi lebih tinggi. Voluntas memilih pekerjaan berikutnya. |
| `/agenda` | Tampilkan ID, status dan jumlah langkah selesai. Isi checkpoint tetap privat. |
| `/clear` | Mulai sesi percakapan baru. Agenda internal agen tetap hidup. |
| `/quit` | Batalkan inferensi Thinking dan tunggu worker selesai sebelum Machina dimatikan. |

### Kontrak eksekusi

- [ThinkingLoop](thinking.cpp) memakai thread tersendiri. Saat agenda kosong, worker tidur pada condition variable. Tidak ada pemanggilan model berkala. Perintah di atas merupakan sumber aktivitas M2. Bantuan sinkron ditambahkan pada M4. Sejak M5, worker juga mengevaluasi kesiapan setelah 60 detik hening.
- Satu Coordinator dan Voluntas melayani kedua siklus. Goal memakai sesi khusus lam-thinking dengan horizon Session. Reply tetap memakai ID percakapan. Voluntas memilih berdasarkan select_next. Nilai urgensi uji 0,25 dan 1,0 mengikuti penilaian bawaan Voluntas. Tenggat dievaluasi saat idle atau di batas langkah. Pekerjaan baru yang langsung terpilih dapat menyela langkah yang sedang berjalan.
- Satu Machina menjalankan inferensi bergantian. SpeakerSlot meminta pembatalan kooperatif dan menunggu Thinking melepaskan perangkat. Aktivitas A tetap Active selama sapaan. Waktu tunggu bergantung pada respons abort backend, termasuk saat pemuatan model atau prefill.
- Ketika Voluntas memilih B di atas A, worker meminta direktif Pause untuk A. Setelah B selesai atau gagal, direktif Resume mengembalikan pekerjaan yang ditangguhkan ke seleksi Voluntas. Fragmen inferensi terputus dibuang. Langkah yang belum selesai diulang dari checkpoint terakhir.
- Untuk pengujian M2, satu tugas menghasilkan dua keluaran singkat, yaitu informasi utama dan kesimpulan dengan batas informasi. Maksimum 96 token per inferensi. Keluaran kosong atau tidak lengkap menggagalkan tugas tanpa membuat episode Speaker. Anggaran dihitung dalam langkah yang berhasil diselesaikan, bukan jumlah retry.
- Voluntas menyimpan tujuan di summary, fokus di topic_id, serta hasil, pertanyaan terbuka, ID catatan Memoria dan jumlah langkah tersisa di payload. Contextus menyusun ulang prompt pada setiap langkah. Catatan dibaca kembali sesuai ID dan filter publik M1. Setiap permintaan memakai reset_session=true. Tidak ada ketergantungan pada KV cache.
- Sejak M3, agenda disimpan di SQLite. Hasil Thinking tidak dikirim ke chat, TTS, atau penyimpanan episode.

### Pengujian

Tes standar menggunakan generator terkendali dengan Voluntas, Contextus, Persona dan Memoria asli. Tes perangkat opsional menggunakan Qwen3 dan memerlukan akses DRM. Keduanya memakai direktori sementara.

```sh
ctest --test-dir build -R '^agent-thinking$' --repeat until-fail:20 --output-on-failure
build/apps/agent/agent-thinking-tests --live
```

Skenario menguji bangun terjadwal, penyelesaian langkah pertama A, perebutan perangkat oleh sapaan, interupsi oleh B, pemulihan A dengan prompt identik, kondisi idle dan penghentian worker. Pada uji perangkat, callback token pertama menyinkronkan kedua interupsi agar pembatalan dapat diperiksa secara deterministik. Langkah shutdown menggunakan generator terkendali.

Verifikasi 25 Desember 2026 pada build Release RK3588 dengan Qwen3 lokal

- 17 dari 17 tes regresi terpilih lulus. Tes agent-thinking lulus 20 kali berturut-turut.
- Tes perangkat mengonfirmasi dua FinishReason::Cancelled, satu saat sapaan dan satu saat B menyela A. B dan A masing-masing selesai 2/2. Prompt langkah kedua A tetap identik setelah kedua interupsi, termasuk referensi catatan yang dimuat ulang. Hanya dua giliran Speaker yang menghasilkan episode.
- Uji CLI di pseudo-terminal menampilkan status deferred untuk `/after 600 anggrek` melalui `/agenda`, kemudian keluar dengan kode 0 saat `/quit`.

## M3

Consilium menggunakan satu agenda SQLite di `voluntas/agenda.sqlite` dalam direktori data agen. Sesi tetap `lam-thinking` dengan horizon `Session` memisahkan tugas Thinking dari pemilihan Reply Speaker. Hanya satu proses agen dapat membuka direktori data yang sama.

Saat startup dan sebelum setiap langkah, agen memeriksa checkpoint dan konteks terkini.

- Topik ditutup setelah 24 jam (`thinking_ttl_hours`) sejak waktu yang lebih akhir antara kemajuan terakhir dan jadwal mulai.
- Jam mundur menunda aktivitas sampai waktu terakhir yang tercatat tercapai. Perubahan profil Persona memicu pemeriksaan ulang setiap lima menit. Perubahan emosi memperbarui konteks tanpa memutar ulang stimulus.
- Referensi Memoria yang hilang atau berubah versi memblokir pelanjutan otomatis. CLI belum menyediakan peninjauan manual.
- Voluntas memilih tugas yang memenuhi syarat berdasarkan prioritas. Gunakan `/agenda` untuk memeriksa progres setelah restart.

Checkpoint menyimpan identitas operasi sebelum inferensi. Hasil dan progres disimpan bersama sehingga langkah yang sudah tersimpan dilewati. Inferensi tanpa hasil tersimpan dapat diulang. Durasi aktif memakai jam monoton dan mengecualikan waktu mati serta bagian langkah yang hilang saat SIGKILL. Jaminan ini hanya berlaku untuk langkah Thinking tanpa efek eksternal.

Pada 28 Desember 2026, uji dengan jam terkendali, SQLite, Persona, Memoria dan generator simulasi lulus lima kali berturut-turut. Uji mencakup restart normal, SIGKILL saat langkah kedua, kedaluwarsa, jam mundur, bukti hilang atau berubah, perubahan profil dan emosi, prioritas serta penguncian direktori.

```sh
ctest --test-dir build -R '^agent-temporal$' --repeat until-fail:5 --output-on-failure
```

## M4

[Routing](routing.cpp) menjalankan tiga jalur percakapan. Speaker dapat menjawab langsung. Intentio memicu bantuan sebelum jawaban untuk `chat.reason` dan `task.plan`. Speaker juga dapat memanggil `request_thinking(topic)` sekali. Semua permintaan pada satu giliran merujuk ke satu tujuan, yaitu menjawab pesan saat ini. Pemicu kedua menggunakan hasil yang sudah tersedia.

[Consilium](../../modules/consilium/submodules/orchestration/consilium-coordinator/src/assistance_policy.hpp) memeriksa izin, status aktif, prioritas dan batas iterasi. Bantuan memakai sesi `lam-assist` dengan horizon Session di agenda SQLite yang sama. Worker latar menyerahkan perangkat melalui SpeakerSlot selama bantuan sinkron dan jawaban Speaker. Aktivitas manual M2 tetap memakai dua langkah tanpa alat.

- Pada pesan pertama, agen meminta Machina memuat model secara sekuensial sebelum memulai anggaran bantuan. Batas tiga inferensi atau 60 detik berlaku untuk bantuan saja. Pembatalan bersifat kooperatif. Hasil setelah tenggat ditolak meskipun backend terlambat berhenti.
- Thinking menyusun konteks lewat Contextus dan memanggil satu fungsi per inferensi. `recall(query)` mencari catatan eksplisit melalui Memoria dengan filter M1. Inferensi terakhir hanya mengizinkan `report_result(text)`. Speaker menerima kesimpulan sebagai data.
- Checkpoint memuat sesi percakapan, giliran, ID permintaan, revisi, operasi dan hasil. Setelah restart, bantuan yang belum selesai dibatalkan karena Speaker asal sudah tidak menunggu. Aktivitas latar tetap mengikuti pemulihan M3.
- Keluaran fungsi harus berupa satu objek JSON dengan `name` dan `arguments` di antara tag `<tool_call>` dan `</tool_call>`. Speaker membungkus teks publik dalam `{"type":"public","text":"..."}`. ChatCLI hanya menerima teks setelah validasi lengkap. Keluaran terpotong, kunci duplikat, campuran fungsi dan jawaban, atau format tidak dikenal ditolak. Filter awal juga menolak kurung kurawal dalam teks, sehingga contoh kode tertentu belum bisa ditampilkan.
- Bantuan asinkron, perubahan memori, stimulus, intensi baru dan komunikasi proaktif melalui fungsi belum diaktifkan.

Uji dari akar repositori dengan perintah berikut.

```sh
ctest --test-dir build -R '^agent-routing$' --repeat until-fail:5 --output-on-failure
./build/apps/agent/simulacrum-agent config/llm.machina.json 'bandingkan dua usulan ini dan pilih satu'
```

Verifikasi 28 Desember 2026 pada RK3588 dengan Qwen3-4B W4A8 dan seed 42.

- Uji perangkat untuk sapaan menghasilkan teks publik. Uji analisis sebagai pesan pertama menghasilkan satu tugas bantuan dengan satu operasi `report_result` yang dikonfirmasi lewat SQLite. Model menyatakan tidak ada catatan eksplisit untuk dibandingkan. Uji ini memeriksa jalur eksekusi, bukan ketepatan analisis.
- Tes deterministik menggunakan rekaman keluaran M0, generator simulasi, Memoria dan SQLite aktual. Kasus mencakup dua pemicu Intentio, permintaan Speaker, deduplikasi, recall, fungsi terlarang, keluaran rusak, interupsi, timeout, hasil usang dan batas iterasi. Setelah koneksi pemeriksa SQLite dibuka sebelum worker aktif, 30 pengulangan berturut-turut lulus. Seluruh 19 tes regresi terpilih lulus.

## M5

Saat CLI dibiarkan terbuka, [ThinkingLoop](thinking.cpp) memakai jam monoton untuk menghitung 60 detik sejak startup atau pelepasan perangkat oleh Speaker. Tugas siap di Voluntas didahulukan. Saat idle, [Behavior](../../modules/consilium/submodules/behavior/activity.hpp) memeriksa snapshot Persona dan hingga empat catatan eksplisit terbaru dari Memoria. Catatan harus aktif, bebas konflik dan diizinkan masuk konteks. Tidak ada pembacaan episode chat untuk membuat fokus.

| Kondisi | Keputusan |
|---|---|
| Belum 60 detik, perangkat sibuk, tugas siap atau bukti kosong | Istirahat |
| Vigilance atau intensitas negatif ≥ 0,8 | Istirahat dan periksa ulang setelah 60 detik |
| Satu catatan layak | Mengingat |
| Beberapa catatan dan intensitas positif lebih tinggi daripada negatif | Melamun |
| Beberapa catatan lainnya | Eksplorasi rasa ingin tahu |

### Pemilihan dan pemulihan fokus

1. Consilium membuat Goal privat pada sesi SQLite `lam-thinking`. Satu kumpulan ID dan versi kandidat mendapat satu siklus, termasuk jika siklus gagal. Saat bukti sama atau kosong, worker tidur hingga ada aktivitas berikutnya. Tidak ada inferensi berkala selama istirahat.
2. [Thinking](spontaneous.hpp) menerima catatan bernomor melalui Contextus. Kutipan panjang dipotong sesuai anggaran konteks. Panggilan `choose_focus` memilih satu atau dua nomor berbeda dan menyusun topik. Checkpoint menyimpan fokus dan referensi terpilih. Nomor di luar kandidat ditolak.
3. Hanya catatan terpilih yang disertakan pada inferensi kedua. `report_result` melaporkan asosiasi dan boleh mengusulkan pergeseran fokus, keinginan, atau komunikasi. Usulan hanya tersimpan di agenda. Tidak ada pengiriman proaktif, penambahan fakta, atau eksekusi keinginan.
4. Catatan sumber adalah bukti tentang apa yang dicatat pengguna. Hasil melamun diberi label imajinasi. Asosiasi lainnya diberi label inferensi. Setelah interupsi atau restart, M3 memvalidasi ulang referensi dan Persona. Langkah yang belum menghasilkan checkpoint dapat diulang. Batas dua inferensi berlaku untuk langkah yang berhasil disimpan.

Gunakan `/agenda` untuk melihat penanda `spontaneous` dan progres tanpa isi privat. Untuk demonstrasi, kirim dua pesan terpisah, misalnya `Catat: Saya merawat anggrek di kebun.` dan `Catat: Saya membuat sensor kelembapan tanah.`, lalu biarkan CLI terbuka. Pemuatan awal model dan inferensi menambah waktu setelah batas hening.

```sh
ctest --test-dir build -R '^agent-spontaneous$' --repeat until-fail:10 --output-on-failure
build/apps/agent/agent-spontaneous-tests --live
```

Kedua tes memakai jam hening simulasi dan direktori data sementara. Mode live mencetak panggilan model untuk inspeksi pada dua catatan sintetis. CLI normal tidak mencetaknya.

### Hasil verifikasi M5 pada 28 Desember 2026

- Build Release berhasil. Seluruh 20 tes terpilih lulus. Tes M5 lulus 10 kali berurutan dengan waktu hening simulasi. Kasus mencakup ambang emosi, prioritas, batas empat kandidat, pemilihan satu atau dua sumber, keluaran yang tidak sah, interupsi Speaker, pemulihan fokus setelah restart, dan istirahat tanpa penulisan fakta atau episode baru.
- Uji pertama Qwen3-4B W4A8 di RK3588 (seed 42) menyalin label aktivitas sebagai topik. Label itu kemudian dihilangkan dari prompt pemilihan. Validator menolak penyalinan label sebagai topik dan pengulangan topik sebagai asosiasi.
- Uji ulang memakai model yang sama, dua catatan sintetis, dan jam hening simulasi. Qwen memilih kedua sumber dan membentuk pertanyaan “Bagaimana cara menggabungkan sensor kelembapan tanah dengan perawatan anggrek?” Kedua langkah selesai dalam 163,418 detik termasuk pemuatan model. Angka ini berasal dari satu uji, tanpa menunggu 60 detik nyata.
- Laporan asosiasi masih repetitif dan memakai sudut pandang orang pertama. Sistem menyimpannya sebagai inferensi privat. Validasi struktur belum menilai mutu semantik. Kualitas asosiasi dan biaya pemindaian sektor fakta serta riwayat agenda pada penyimpanan besar masih perlu diukur.

## M6

[Behavior](../../modules/consilium/submodules/behavior/README.md#m6--motivasi-sebelum-seleksi) menghitung tiga drive global sebelum aktivitas spontan dipilih atau dilanjutkan. Saat rest ≥ 0,8 atau curiosity < 0,2, Consilium menunda aktivitas spontan dan memeriksa kembali setelah 60 detik. Aturan M5 untuk emosi, ketersediaan perangkat, agenda dan bukti tetap berlaku. Emosi tidak menambah bobot trait untuk kedua kalinya. Social belum memicu pesan, perubahan gaya atau aktivitas mandiri.

- Setelah Memoria menyimpan dan melakukan flush, ID episode lengkap mengurangi social dan ID catatan eksplisit baru meningkatkan curiosity. Pengiriman parsial atau dibatalkan tidak menghasilkan kejadian ini.
- Laporan akhir aktivitas `explore` memerlukan referensi aktif, layak, tidak kosong dan versi yang sama saat hasil diterima. Hanya hasil yang tersimpan di Voluntas dengan penanda `drive_event` yang mengurangi curiosity. Recall saja, bantuan sinkron, imajinasi dan pengulangan hasil lama tidak menguranginya.
- Durasi panggilan generator Thinking mencakup bantuan sinkron, aktivitas latar, pembatalan serta waktu backend menunggu model. Inferensi Speaker tidak menambah beban rest.
- Nilai bertahan saat `/clear` dan restart di `behavior/drives.sqlite` dalam direktori data agen. Tidak ada pemrosesan ulang riwayat M1–M5 saat pertama kali mengaktifkan M6. Voluntas dapat mengirim ulang operasi eksplorasi yang sudah ditandai setelah restart. Behavior memeriksa kunci unik sebelum menerapkan perubahan.

Memoria, Voluntas, dan Behavior memakai transaksi terpisah. Jika proses mati tepat setelah flush Memoria sebelum transaksi Behavior, perubahan drive dari giliran itu dapat terlewat. Waktu sejak checkpoint terakhir hingga penghentian mendadak mengikuti aturan offline. Nilai maksimal saat ini adalah parameter simulasi awal, belum dikalibrasi dengan sesi penggunaan panjang.

Verifikasi 28 Desember 2026 pada build Release RK3588. Sebanyak 22 tes terpilih lulus. Tes simulasi Behavior dan integrasi agen masing-masing lulus 10 kali berturut-turut. Tes agen memakai Persona, Memoria, Voluntas dan SQLite aktual dengan generator pengganti terkontrol. Tidak ada pengukuran inferensi NPU baru untuk M6.
