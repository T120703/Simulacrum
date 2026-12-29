# Simulacrum Agent

Jalankan dari akar repositori. Konfigurasi bawaan `simulacrum-agent` memakai
[config/llm.api.machina.json](../../config/llm.api.machina.json) (Google Gemini
OpenAI-compatible `gemini-3.5-flash-lite` dengan `GEMINI_API_KEY` dari environment
atau berkas `.env` lokal). Untuk inferensi lokal Qwen3 pada NPU RK3588, kirim
argumen `config/llm.machina.json` (atau set `SIMULACRUM_AGENT_MODEL=config/llm.machina.json`).

```sh
cmake -S . -B build -DMACHINA_ENABLE_OPEN_RKNPU2=ON
cmake --build build --target simulacrum-agent agent-history-tests agent-grounding-tests agent-conversation-tests agent-delivery-tests agent-chat-ui-tests agent-thinking-tests agent-temporal-tests agent-routing-tests agent-spontaneous-tests agent-drive-tests agent-object-tests agent-m8-tests consilium_drive_tests -j3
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
- Selain jawaban atas pertanyaan agen saat grounding aktif, awalan eksplisit seperti `Catat:`, `Ingat:`, `Ingat bahwa ...`, `Tolong ingat ini:` dan `Remember that ...` yang menghasilkan catatan pencarian. Catatan mereferensikan episode dan ID kejadian. Recall leksikal dibatasi pada empat catatan yang sesuai.
- `/clear` membuka sesi percakapan baru dan mereset riwayat, status intent lokal serta sesi ekspresi. Persona dan catatan persisten tetap ada. Perintah ini tidak menghapus arsip.
- Tanpa pemicu `chat.tidak_tahu`, sapaan tunggal yang dikenali sebagai chat.chitchat memberi satu stimulus ringan. Profil Lam dan besaran stimulus ada di [settings.json](../../config/agent-m1/settings.json).
- ChatCLI memanggil callback setelah render dan setelah thread generasi selesai. Satu ID kejadian hanya dapat diselesaikan sekali. Tanpa teks, ekspresi tidak di-commit. Untuk keluaran parsial, fase Opening berlangsung hingga teks kalimat berikutnya dimulai, lalu Main. Closing memerlukan hasil lengkap. Batas kalimat merupakan perkiraan karena model tidak menyediakan marker fase. Keluaran terpotong atau dibatalkan tidak disimpan sebagai episode.
- Dua penulisan episode dan catatan belum membentuk satu transaksi lintas sektor. Kegagalan penulisan dilaporkan. Pemulihan M3 hanya mencakup aktivitas Thinking.

### First-memory-grounding (Two-Stage Consilium)

Mode ini aktif secara bawaan. Ubah [first-memory-grounding.json](../../config/agent-m1/first-memory-grounding.json) lalu mulai ulang agen.

```json
{
  "enabled": true,
  "ask_on_gap": true
}
```

Alur eksekusi [Conversation::begin](conversation.cpp) memisahkan pipeline **Persona** dan **Behavior::Motivation** sebelum keduanya digabungkan kembali ke **Final Consilium** dan **Final Behavior**, tanpa hardcode regex/teks keraguan di C++:

1. **Evidence (`Memoria::recall`)**: Menyaring catatan eksplisit pengguna (`explicit-user-note`) dan memeriksa `Memoria::GroundingReport` (`GroundingStatus::Grounded`). Fakta kosong, belum mencukupi, konflik, diblokir kebijakan, atau `HypothesisOnly` diperlakukan sebagai `memory_miss`.
2. **Stage 1 — Perception (`Intentio` read-only)**: Mengevaluasi pack `lam`, `tool`, `grounding_exact`, `grounding_cues`, dan `grounding_policy` (termasuk `derived` & `enrich`) tanpa mengirim ke Voluntas untuk menghasilkan sinyal stimulus Persona (`persona.stimulus`, `persona.stimulus_extra`).
3. **Stage 2A & 2B — Pipeline Terpisah**:
   - **Persona**: Menerapkan stimulus dari hasil `enrich` Stage 1 (`confusion` dari `memory_miss`, `curiosity` dari `knowledge_gap`, atau `amusement` dari `chat.chitchat`) berdasarkan [settings.json](../../config/agent-m1/settings.json).
   - **Behavior::Motivation**: Mengambil snapshot drive (`curiosity`, `social`, `rest`, `postpone`) secara independen dari Persona.
4. **Stage 3 — Final Consilium (`ConsiliumCoordinator::process_turn`)**: Menerima state gabungan (`memory.*`, `persona.*`, `behavior.*`, `turn.stage="final"`), mengevaluasi `triggers.guards` (memblokir `chat.reason` dan `task.plan` saat `memory_miss`), `derived` (`chat.tidak_tahu`, `chat.ask_gap` dengan gerbang `persona.vigilance < 0.8` dan `behavior.rest < 0.8`, `mem.gap_answer_candidate`, `grounding.verify_evidence`), `enrich` (`grounding.mode`, `grounding.allow_tools`, `grounding.ask_gap`, `behavior.tag*`), serta mengirim satu `Reply` ke Voluntas.
5. **Stage 4 — Final Behavior (`behavior::Session::preview`)**: Menggunakan snapshot Persona + tag dari Final Consilium (`epistemic_uncertainty`, opsional `curious_gap`) untuk memilih pola dan exemplar keraguan dari katalog [behavior_grounding.json](../../config/agent-m1/behavior_grounding.json) (`lam.epistemic_hesitation` atau `lam.curious_uncertainty`).

- **Lapis-1 (`memory_miss`)**: Speaker berjalan tanpa alat (`grounding.allow_tools=false`) dan [routing.cpp](routing.cpp) menegakkan exemplar keraguan dari `Behavior` (`plan.response`) agar jawaban karangan tidak pernah lolos. Lihat intent `chat.tidak_tahu`, ekspresi `lam.epistemic_hesitation`/`lam.curious_uncertainty`, dan rute `memory-miss` melalui `/status` atau F2.
- **Lapis-2 (`verify_evidence`)**: Saat ada kecocokan leksikal terverifikasi, Speaker diizinkan menjawab dengan `{"type":"public","text":"..."}` hanya jika catatan benar-benar menjawab pesan, atau ragu secara formal melalui `{"type":"uncertain","text":"..."}` (rute `evidence-uncertain`) tanpa mengarang fakta di luar catatan.
- **Sapaan sosial ter-grounding (`social_unknown` / `social_known`)**: Sapaan tunggal (`halo`, `hai`, `selamat pagi`, `permisi`) dipisahkan dari `chat.tidak_tahu` lewat `Intentio` (`chat.greeting_unknown` / `chat.greeting_known`), memakai identitas diri (`persona.identity` & `persona.style` dari [persona_identity.json](../../config/agent-m1/persona_identity.json)), riwayat episodik (`memory.has_prior_episodes`), memori lawan bicara (`interlocutor.known`), dan katalog [behavior_social.json](../../config/agent-m1/behavior_social.json):
  - Pertemuan pertama (`episodes == 0`, lawan bicara belum dikenal) → `lam.cautious_greeting` (*"Halo, siapa kamu? Saya belum mengenalmu sebelumnya."*) dan membuka `open_identity_gap`.
  - Pernah berbincang (`episodes > 0`, belum tahu nama) → `lam.returning_unknown_greeting` (*"Halo lagi. Sepertinya saya masih belum tahu namamu, siapa kamu?"*).
  - Lelah (`behavior.rest >= 0,8`), waspada (`persona.vigilance >= 0,8`), `ask_on_gap=false`, atau sapaan berulang di sesi yang sama → `lam.brief_greeting` (*"Halo."*).
  - Jawaban perkenalan (mis. *"Saya Budi"*) diklasifikasikan lewat `mem.identity_answer_candidate` (rute `identity-answer`) dan disimpan sebagai `atomic.fact` bertag `interlocutor` (`lookup_key: interlocutor.identity`). Sapaan berikutnya mengaktifkan `chat.greeting_known` + `lam.familiar_greeting` dengan injeksi catatan identitas pengguna tanpa mengarang detail tambahan.
- **Pencatatan memori natural 3 tingkat (`History` → `Episode` → `Atomic`)**: Aktif secara bawaan melalui [memory_consolidation.json](../../config/agent-m1/memory_consolidation.json) (dapat dinonaktifkan dengan `SIMULACRUM_MEMORY_CONFIG=apps/agent/consolidation-off.json`):
  - **Tier 1 — `History` (catatan penuh satu sesi tanpa kompresi)**: Seluruh giliran lengkap sesi aktif disimpan utuh di `history/memory_ledger.sqlite` ([memory_pipeline.cpp](memory_pipeline.cpp)). Pernyataan informatif natural tanpa perintah `Catat:` diterima lewat intent `chat.natural_statement` (`lam.acknowledge_statement`, rute `natural-statement`) dan langsung dapat dipanggil dalam sesi yang sama.
  - **Tier 2 — `Episode` (tersaring, terkompresi, belum diasosiasikan, berbatas retensi)**: Saat sesi berakhir (`/clear`, penutupan/pemulihan startup, atau mencapai `segment_turns`), `ThinkingLoop` menjalankan `compress_episode` (dapat disela kooperatif oleh `SpeakerSlot`) untuk menyaring basa-basi kosong (`keep=false`) dan mengompresi segmen sesi menjadi satu `episode` di `Memoria` (dirangkai `PrevEpisode`). Episode bertahan lintas sesi hingga batas `max_active_episodes` (default `32`), lalu episode tertua diarsipkan (`archived_cold`).
  - **Tier 3 — `Atomic` (terasosiasi di graf `Memoria`)**: `ThinkingLoop` mengambil episode `unassociated`, mencari catatan atomik lama, lalu menjalankan `commit_atomic` (dan opsional `recall`) untuk mengekstrak `atomic.fact` / `atomic.preference` / `atomic.decision` / `atomic.state` / `atomic.procedure` (termasuk `interlocutor.identity`), menautkan `OriginEpisode`, asosiasi antar-atomik (`RelatedTo`, `Supports`, `DependsOn`, `Contradicts`), atau `supersede` untuk ralat. Pernyataan pengguna memakai `epistemic=user_fact`; dugaan memakai `epistemic=hypothesis` (otomatis ditahan Lapis-1 grounding).
  - **Urutan prioritas recall**: `Conversation::recall_evidence()` mencari dan menyuntikkan bukti dengan prioritas ketat **`History` (`[Riwayat sesi ini]`) → `Episode` (`[Episode]`) → `Atomic` (`[Memori]`, `allow_graph_expansion=true`)**.
  - Teruji otomatis lewat `ctest --test-dir build -R '^agent-memory-pipeline$' --repeat until-fail:5 --output-on-failure`.
- Gunakan `"enabled": false` untuk mengembalikan perilaku sebelumnya. Variabel `SIMULACRUM_GROUNDING_CONFIG` dapat menunjuk berkas JSON alternatif, termasuk [konfigurasi nonaktif untuk pengujian](grounding-off.json).

#### Mengisi celah pengetahuan

Dengan `ask_on_gap` aktif, pertanyaan tanpa hasil recall terverifikasi memicu stimulus `knowledge_gap` untuk emosi `curiosity` (kekuatan 0,35) bersama `confusion`. Bila agen tidak sedang lelah (`behavior.rest < 0,8`) dan tidak dalam kewaspadaan tinggi (`persona.vigilance < 0,8`), Final Consilium mengaktifkan `chat.ask_gap` dan Final Behavior memilih pola `lam.curious_uncertainty`. Setelah pertanyaan lanjutan terkirim lengkap, Behavior menaikkan drive C sebesar 0,10 hingga maksimum 1, sekali per episode. Agen hanya bertanya pada giliran Speaker. Sapaan biasa dan perintah mencatat tidak membuka pertanyaan.

Contoh percakapan dengan penyimpanan kosong:

> Pengguna — Apa kode proyek kenanga?
> Agen — Saya tidak tahu. Saya bingung karena belum menemukan ingatan yang sesuai. Boleh beri tahu saya jawabannya? Saya akan mengingat jawabanmu.
> Pengguna — KUNING732
> Agen — Terima kasih, saya akan mengingat jawabanmu.

Agen menunggu satu pesan dalam sesi yang sama. Deteksi pertanyaan, sapaan, dan penolakan dikelola secara deklaratif di [intents.json](../../config/agent-m1/intents.json) (`grounding_exact`, `grounding_cues`, `grounding_policy`). Untuk kandidat jawaban singkat (`mem.gap_answer_candidate`, gabungan pertanyaan dan jawaban maksimal 640 byte), model yang dipilih menilai relevansi lewat permintaan terpisah. Model hanya memberi keputusan. Setelah konfirmasi pengiriman, agen menyimpan teks asli pertanyaan dan balasan sebagai satu fakta bertanda `gap-answer` yang bisa dipanggil lintas restart. Penilaian relevansi dapat keliru dan tidak memverifikasi kebenaran isi.

Penolakan yang dikenali, pertanyaan baru, `/clear`, dan restart mengakhiri penantian. Jika klasifikasi melewatkan jawaban, gunakan `Catat:`. Untuk tetap memakai grounding tanpa pertanyaan lanjutan dan penyimpanan otomatis, setel `"ask_on_gap": false`. Mode CLI satu pertanyaan tidak mempertahankan penantian antarproses.

Penambahan `confusion` mengubah revisi registri emosi Persona. Sesuai aturan pemulihan M3, checkpoint Thinking dari revisi lama dapat ditunda dengan alasan `profile_changed`. Periksa `/agenda` setelah pembaruan.

Tes `agent-grounding` memeriksa kedua nilai `enabled`, pemilihan pola Behavior (`lam.epistemic_hesitation`/`lam.curious_uncertainty`), gating kelelahan `behavior.rest >= 0.8`, penolakan `HypothesisOnly` dari `Memoria::GroundingReport`, serta amplop `{"type":"uncertain"}` pada jalur `verify_evidence`. Skenario regresi percakapan, routing, Chat UI, drives, dan M8 menggunakan konfigurasi nonaktif untuk menguji jalur bantuan tanpa catatan.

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
| `/status` | Tampilkan ringkasan Thinking, Persona, drive global, objek motivasi, dan jumlah sektor Memoria tanpa teks catatan mentah. |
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

## M7

[Conversation](conversation.cpp) menyinkronkan proyeksi objek motivasi dari catatan eksplisit Memoria ke [registry Behavior](../../modules/consilium/submodules/behavior/objects.cpp) saat startup, setelah penyimpanan catatan baru, dan sebelum pemilihan aktivitas spontan. Kandidat yang sedang dipakai agenda terbuka pada `lam-thinking` di-pin agar tidak tergusur batas retensi 256 objek.

- [ThinkingLoop](thinking.cpp) memeringkat objek aktif memakai drive global dan kebutuhan lokal, memilih hingga empat kandidat teratas, lalu menentukan aktivitas lewat `hybrid()`. Saat tidak ada objek layak, agen beristirahat tanpa membuat tugas baru.
- `choose_focus` dapat memilih satu objek atau menggabungkan dua objek kandidat. Penyelesaian topik A memperbarui pemenuhan lokal, `habituation`, dan referensi `activity` hanya pada objek terpilih tanpa menutup B.
- Usulan `desire` dari `report_result` divalidasi Consilium (`private_desire`) agar tidak menyalin fokus/asosiasi atau memuat `{}`/`tool_call`. Bila valid, registry hanya menyimpan ID tugas Voluntas tanpa menyalin teks usulan; siklus berikutnya memuat kembali teks tersebut dari Voluntas sebagai konteks privat non-fakta bila referensi dan versinya masih sama.
- `object_batch` dihitung dari pasangan `(memory_id, version)` objek aktif agar pemulihan atau usulan baru tidak memicu loop spontan tanpa bukti baru. Saat restart, `ThinkingLoop::recover()` memutar ulang `complete()` secara idempoten untuk tugas yang selesai, dan memblokir tugas terbuka dengan alasan `stale_object` bila objeknya sudah digantikan bukti baru, terhapus, berubah versi, atau dorman.

```sh
ctest --test-dir build -R '^agent-objects$' --repeat until-fail:10 --output-on-failure
```

Verifikasi 28 Desember 2026 pada build Release RK3588. Seluruh 23 tes terpilih lulus dan `agent-objects` lulus 10 kali berturut-turut. Pengujian mencakup pemeringkatan multi-drive, pemenuhan lokal independen A/B, pengaktifan ulang bukti baru tanpa duplikat, kombinasi dua objek dan `peer`, validasi serta penolakan usulan `desire`, dormansi 24 jam, jam mundur, batas retensi 256 dengan pin, idempotensi replay, dan pemblokiran `stale_object` lintas restart memakai Persona, Memoria, Voluntas dan SQLite aktual dengan generator pengganti terkontrol. Tidak ada pengukuran inferensi NPU baru untuk M7; validasi perangkat nyata penuh dilakukan pada M8.

## M8 — Validasi akhir pada RK3588

[test_m8.cpp](test_m8.cpp) menjalankan lima skenario terintegrasi dengan penyimpanan terisolasi dalam dua mode terpisah: simulasi deterministik (CTest `agent-m8`) dan perangkat nyata RK3588 (`--live` dengan Qwen3-4B W4A8).

```sh
ctest --test-dir build -R '^agent-m8$' --repeat until-fail:10 --output-on-failure
SIMULACRUM_GROUNDING_CONFIG=apps/agent/grounding-off.json ./build/apps/agent/agent-m8-tests --live
```

### Temuan sesi panjang pada RK3588

Pada uji live sesi panjang pertama, Qwen3-4B meniru riwayat tiga giliran `assistant` sebelumnya yang berbentuk teks polos dan mengeluarkan teks polos tanpa amplop JSON pada giliran keempat (`halo`). [Routing](routing.cpp) diperbaiki agar salinan pesan `assistant` sebelumnya pada prompt Speaker dibungkus dengan amplop `{"type":"public","text":"..."}` yang konsisten tanpa mengubah isi riwayat, Memoria, maupun validasi ketat [envelope.hpp](envelope.hpp). Setelah perbaikan ini, 8/8 giliran sesi panjang lulus pada RK3588.

### Verifikasi 28 Desember 2026

- **Simulasi deterministik** — 24/24 tes terpilih lulus, `agent-routing` lulus 5/5, dan `agent-m8` lulus 10/10 berturut-turut (total 8,21 detik). Mode deterministik memilih tepat satu objek (`refs=1`), memverifikasi pemblokiran `changed_evidence` saat bukti berubah, pemulihan langkah kedua saat bukti tetap, pemenuhan lokal A, penurunan `curiosity` global, kelangsungan B sebagai kandidat teratas, idempotensi replay, 10 giliran sesi panjang, dan 0 panggilan inferensi selama diam.
- **Inferensi perangkat nyata RK3588** — Build Release, `Qwen3-4B-W4A8-Mixed-QQQ-Rot-RK3588.rkopen` melalui [llm.machina.json](../../config/llm.machina.json), konteks 8192, `thinking_mode=disabled`, seed 42, 4 thread, NPU mask 7. Total durasi 5 menit 59 detik. Pada M8.2, Qwen3 menggabungkan kedua objek proyek (`refs=2`) membentuk fokus *"Bagaimana mengatur jadwal penyiraman anggrek otomatis dan kapasitas panel surya untuk sensor kebun?"*; sapaan dan bantuan kompleks berjalan dengan pembatalan kooperatif Thinking; cabang bukti berubah memblokir tugas dengan `changed_evidence`; cabang bukti relevan menyelesaikan langkah kedua, menurunkan `curiosity` global, dan catatan lanjutan pada `[daya]` membuka kembali B tanpa menduplikasi atau membuka kembali A. Seluruh 8 giliran sesi panjang lulus tanpa kebocoran konteks, pengulangan efek, atau komunikasi proaktif tanpa izin.

| Metrik | Acuan M0 (`run2-dual`, 8 tok, prompt pendek) | M8 RK3588 Live (agen penuh + riwayat + alat) |
|---|---:|---:|
| Cold load / preload | 84,78 s | 85,06 s |
| Peak RSS awal / sesudah load | 3143,3 MiB (4 req) | 3089,4 MiB (preload) |
| Peak RSS keseluruhan proses | 3377,1 MiB | 3738,8 MiB (S1–S4) → 3741,7 MiB (sesudah S5, +2,9 MiB) |
| Median first-token Speaker warm | 1071,6 ms | 2671,6 ms (11 sampel; total median 7055,1 ms) |
| Abort Thinking hingga kembali | 152,5 ms | 124,3 ms |
| First-token Speaker sesudah abort | 2993,7 ms | 4643,3 ms (total 7732,4 ms) |
| Median total langkah Thinking | — | 12645,9 ms |
| Pertumbuhan agenda Voluntas | — | 7 baris (S4) → 16 baris (S5), 0 terbuka, 49,15 KiB; `object_registry` 2 baris (794 byte) |
| Penggunaan NPU / CPU saat diam (5,00 s) | — | 0 panggilan inferensi Machina, CPU proses 0,62 ms; sysfs `rknpu_ondemand` tetap melaporkan `100@1000000000Hz` |

- **Catatan terbuka** — Latensi warm dan peak RSS M8 lebih tinggi daripada M0 karena konteks agen penuh (system prompt, arahan ekspresi, riwayat multi-giliran, catatan memori, skema alat, serta SQLite Memoria/Voluntas/Behavior) tanpa KV persisten pada `open_rknpu2`; ambang produk akhir tetap menjadi keputusan arsitek sebagaimana dicatat pada M0. 18 target uji sub-modul Consilium lain tidak dikompilasi di `build/` dan tidak ikut dijalankan. Bantuan asinkron serta fungsi pengubah keadaan dari M4 tetap nonaktif sesuai batas v0.9.

## Integrasi Chat Interface (TUI)

[ui_bridge.hpp](ui_bridge.hpp) menghubungkan snapshot baca-saja dari [Conversation](conversation.hpp) dan [ThinkingLoop](thinking.hpp) ke tiga panel [ChatCLI](../../modules/chat-interface/include/chat-interface/chat_cli.hpp) pada utas UI melalui `set_idle_tick_handler` (250 ms), `after_first_render`, dan `set_delivery_handler`.

- **Panel kiri (`chat`, F1)**: Percakapan publik Speaker yang sudah tervalidasi amplop JSON. Tidak ada fokus privat, isi checkpoint, atau JSON mentah yang masuk ke panel ini.
- **Panel kanan atas (`Thinking & Consilium`, F2)**: Status live Thinking (`idle`/`resting`/`active`/`assisting`), rute giliran terakhir (`direct`/`intent-assist`/`speaker-assist`), intent/ekspresi/fase pengiriman, dan ringkasan agenda Voluntas tanpa isi checkpoint privat.
- **Panel kanan bawah (`Behavior & Drives`, F3)**: Snapshot afek Persona, drive global Behavior (`C`/`S`/`R` dan gerbang `ready`/`postpone`/`affect_rest`) melalui pembacaan memori tanpa penulisan SQLite (`Motivation::snapshot()`), daftar objek motivasi terperingkat hanya dengan metadata privat (`id` singkat, `score`, `salience`, `habituation`, bendera `Q`/`D`/`P`, pemenuhan `C`/`S` tanpa menyalin teks Memoria), dan jumlah sektor Memoria.
- **Bilah status (`stats`)**: Slot streaming `cognitive` menampilkan ringkasan satu baris (`Thinking`, drive `C/S/R`, jumlah objek, dan vigilance), sedangkan slot `log` menampilkan progres pemuatan model, bantuan Thinking, dan generasi Speaker secara langsung.
- **Uji PTY**: `ctest --test-dir build -R '^agent-chat-ui$' --repeat until-fail:5 --output-on-failure` (lulus 5/5; 25/25 tes terpilih lulus).

## Backend API OpenAI-Compatible (`openai_api`)

Machina menyertakan backend `openai_api` (melalui `libcurl` + OpenSSL, aktif bawaan via `MACHINA_ENABLE_OPENAI_API=ON`) yang mendukung endpoint `/v1/chat/completions` dengan SSE streaming, pembatalan kooperatif, pembacaan `usage`/`reasoning_content`, dan jembatan otomatis `tool_calls` native ke amplop `<tool_call>` agar seluruh fitur agen (M1–M8) langsung bekerja dengan model API besar dan cepat.

Gunakan konfigurasi bawaan [config/llm.api.machina.json](../../config/llm.api.machina.json) (Google Gemini OpenAI-compatible `gemini-3.5-flash-lite`) dengan menyalin `.env.example` ke `.env` atau mengekspor `GEMINI_API_KEY` di shell (berkas `.env` diabaikan Git dan tidak menimpa variabel shell yang sudah ada):

```sh
cp .env.example .env
# isi GEMINI_API_KEY=... di dalam .env
./build/apps/agent/simulacrum-agent
```

Untuk kembali ke model lokal RK3588:

```sh
./build/apps/agent/simulacrum-agent config/llm.machina.json
```

Untuk mengganti penyedia, cukup sesuaikan `path` (nama model), `backends.openai_api.base_url`, dan `backends.openai_api.api_key_env`:

| Penyedia | `base_url` | `api_key_env` | Contoh `path` |
|---|---|---|---|
| OpenRouter | `https://openrouter.ai/api/v1` | `OPENROUTER_API_KEY` | `openai/gpt-4o-mini`, `google/gemini-2.5-flash` |
| Groq | `https://api.groq.com/openai/v1` | `GROQ_API_KEY` | `llama-3.3-70b-versatile` |
| DeepSeek | `https://api.deepseek.com/v1` | `DEEPSEEK_API_KEY` | `deepseek-chat` |
| Gemini (OpenAI-compat) | `https://generativelanguage.googleapis.com/v1beta/openai` | `GEMINI_API_KEY` | `gemini-3.5-flash-lite` |
| OpenAI | `https://api.openai.com/v1` | `OPENAI_API_KEY` | `gpt-4o-mini` |
| Ollama / vLLM lokal | `http://127.0.0.1:11434/v1` | `""` (`require_api_key: false`) | `qwen3:32b` |

Uji unit transport HTTP/SSE lokal (tanpa jaringan eksternal):

```sh
ctest --test-dir build -R '^machina_openai_api_tests$' -V
```
