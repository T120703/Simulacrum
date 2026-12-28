# Panduan modul Simulacrum

Delapan pustaka C++17 berikut didaftarkan oleh [CMake proyek](../CMakeLists.txt). Pilih modul berdasarkan tugas aplikasi. Kolom terakhir menunjukkan nama target untuk `target_link_libraries`.

| Tugas | Modul | Target CMake |
|---|---|---|
| Menjalankan model | [Machina](#machina) | `Simulacrum::Machina` |
| Memilih isi konteks | [Contextus](#contextus) | `Simulacrum::Contextus` |
| Menampilkan percakapan di terminal | [Chat Interface](#chat-interface) | `Simulacrum::ChatInterface` |
| Menyimpan dan mencari fakta | [Memoria](#memoria) | `Simulacrum::MemoriaCore` |
| Mengenali maksud dan mengelola agenda | [Consilium](#consilium) | `Simulacrum::Consilium` |
| Mengelola emosi dan sifat per sesi | [Persona](#persona) | `Simulacrum::Persona` |
| Mengirim peristiwa dan memanggil alat | [Nexus](#nexus) | `Simulacrum::Nexus` |
| Mengubah teks menjadi suara | [TTS Expressive](#tts-expressive) | `Simulacrum::TtsExpressive` |

## Arsitektur aplikasi agen

[Program utama](../apps/agent/main.cpp) menghubungkan tiga modul secara langsung. Pada mode satu pertanyaan, argumen perintah masuk langsung ke fungsi pemroses tanpa membuka antarmuka terminal.

```mermaid
flowchart LR
  UI[Chat Interface] -->|pesan| P[process]
  CLI[Argumen pesan] --> P
  P --> H[History.prepare]
  H --> C[Contextus]
  C -->|entri terpilih| H
  H -->|ChatInput| M[Machina]
  M -->|potongan teks dan statistik| UI
  M -->|jawaban berhasil| S[History.commit]
```

[History](../apps/agent/history.hpp) menyimpan maksimal enam pasangan pesan dalam RAM. Aplikasi menyisihkan 512 token jawaban, margin 128, dan panjang prompt sistem. Anggaran masukan dibatasi lagi hingga 4096. Biaya pesan diperkirakan dari jumlah byte, sehingga bisa berbeda dari hitungan tokenizer model. Jawaban kosong, gagal, atau dibatalkan tidak masuk riwayat.

Lima modul lainnya tersedia untuk integrasi terpisah. Misalnya, aplikasi dapat memasok hasil pencarian Memoria ke Contextus melalui penyedia data, atau mengirim teks jawaban ke TTS. Agen ini belum menyimpan percakapan ke Memoria, menjalankan agenda, mengubah emosi, memanggil Nexus, atau membacakan jawaban secara otomatis.

## Membangun dan menguji

Jalankan dari akar repositori. Siapkan CMake 3.16 atau lebih baru, kompiler C dan C++17, Threads, Curses, serta sumber bawaan di `third-party/` termasuk llama.cpp dan SQLite. Jika paket CMake `nlohmann_json` tidak ditemukan, konfigurasi proyek mencoba mengunduhnya.

```sh
cmake -S . -B build
cmake --build build -j 3 --target machina-core-tests contextus-tests \
  chat-interface-tests memoria_facade_tests consilium_facade_tests \
  persona-tests nexus-facade-tests tts-expressive-tests
ctest --test-dir build --output-on-failure -R '^(machina_core_tests|contextus-tests|chat_interface_tests|memoria_facade_tests|consilium_facade_tests|persona-tests|nexus_facade_tests|tts_expressive_tests)$'
```

Untuk menguji satu modul, ambil nama dari kolom kiri tabel berikut untuk kompilasi dan kolom kanan untuk CTest. Nama target dan nama tes dapat berbeda.

| Target kompilasi | Nama tes |
|---|---|
| machina-core-tests | machina_core_tests |
| contextus-tests | contextus-tests |
| chat-interface-tests | chat_interface_tests |
| memoria_facade_tests | memoria_facade_tests |
| consilium_facade_tests | consilium_facade_tests |
| persona-tests | persona-tests |
| nexus-facade-tests | nexus_facade_tests |
| tts-expressive-tests | tts_expressive_tests |

Contoh integrasi untuk target aplikasi yang sudah didefinisikan setelah modul dimuat di CMake proyek.

```cmake
target_link_libraries(aplikasi PRIVATE Simulacrum::Contextus Simulacrum::Machina)
```

Potongan C++ berikut ditempatkan di dalam fungsi. Sertakan header yang ditautkan pada setiap bagian. Tautan ke tes atau aplikasi memuat contoh lengkap beserta penanganan kesalahan.

## Machina

[Header machina/machina.hpp](machina/include/machina/machina.hpp) · [Contoh agen](../apps/agent/main.cpp) · [Tes inti](machina/tests/test_machina_core.cpp)

Machina memisahkan pengaturan mesin, konfigurasi model, dan permintaan per inferensi. Mesin menerima permintaan, menjalankannya pada backend yang sesuai, lalu memberikan peristiwa selama proses dan hasil akhir.

1. Baca JSON dengan `load_model_config()`. Untuk agen, pilih model LLM dengan `context_length` lebih besar dari cadangan aplikasi. Pastikan jalur model dapat dibaca dari direktori kerja.
2. Buat `Machina` dan panggil `configure()` dengan `ConfigSource<MachinaConfig>`. Agen memakai `Sequential` dengan satu permintaan aktif.
3. Isi `GenerateRequest.input` dengan `ChatInput`, atur `options.max_tokens`, dan pasang `on_event` untuk menerima `TextDeltaData`. Teruskan `abort_signal` jika pengguna dapat membatalkan.
4. Panggil `generate(ConfigSource<ModelConfig>(model), req)`. Periksa `result.ok()` dan `result.error_message` sebelum mengambil `result.value.as_text()`. Periksa pointer sebelum membaca teks. Panggil `shutdown()` setelah selesai.

Proyek utama mengaktifkan llama.cpp secara bawaan. [Konfigurasi agen](../config/llm.machina.json) ditujukan untuk RK3588 dengan akses DRM. Pada perangkat tersebut, gunakan langkah berikut.

```sh
cmake -S . -B build -DMACHINA_ENABLE_OPEN_RKNPU2=ON
cmake --build build --target simulacrum-agent -j 3
./build/apps/agent/simulacrum-agent config/llm.machina.json "Berapa 2+2?"
```

Pada perangkat lain, gunakan konfigurasi dan berkas model yang sesuai dengan backend terkompilasi sebagai argumen pertama. Tes inti tidak menjamin model tertentu dapat dimuat.

## Contextus

[Header contextus/contextus.hpp](contextus/include/contextus/contextus.hpp) · [Tes pemilihan](contextus/tests/test_contextus.cpp) · [Arsitektur runtime](contextus/docs/ARCHITECTURE.md)

`Contextus` menyimpan entri berdasarkan ID. `upsert` mengganti entri dengan ID yang sama. `assemble` memproses sumber sesuai urutan dalam profil, mengabaikan entri kedaluwarsa, lalu mengurutkan kandidat tiap sumber menurut prioritas menurun dan ID menaik. Entri yang terlalu besar dilewati agar kandidat berikutnya masih dapat dipilih.

```cpp
using namespace simulacrum::contextus;
Contextus ctx;
ctx.upsert({"a", "history", "Pesan lama", 4, 1, {}});
ctx.upsert({"b", "history", "Pesan baru", 3, 2, 10});
ctx.upsert({"c", "memory", "Fakta", 2, 9, {}});
Profile profil{"chat", 5, {{"history", 1}, {"memory", 2}}};
auto hasil = ctx.assemble(profil, 9);
```

Pada waktu 9, hasil berisi `b` lalu `c` dengan biaya 5. Pada waktu 10, `b` kedaluwarsa. Entri `a` memakai 4 sehingga `c` tidak muat. Pemanggil memasok biaya dan waktu dalam satuan yang konsisten.

Untuk sumber eksternal, berikan `IntentProvider` atau `MemoriaProvider` sesuai aturan profil. Hasilnya hanya berlaku untuk perakitan itu. ID harus unik terhadap entri lokal dan hasil penyedia lain. Lihat [runtime](contextus/include/contextus/runtime.hpp) untuk integrasi melalui target `Simulacrum::ContextusRuntime` bila tersedia.

## Chat Interface

[Header chat-interface/chat_cli.hpp](chat-interface/include/chat-interface/chat_cli.hpp) · [Panduan widget dan API](chat-interface/docs/chat-interface.md) · [Tes](chat-interface/tests/test_main.cpp)

`ChatCLI` mengatur sesi terminal Curses. Tata letak membagi layar menjadi area percakapan, masukan, dan statistik. `GenerationController` mengelola proses generasi. Aplikasi menyediakan fungsi inferensi sehingga tampilan dapat digunakan dengan mesin yang berbeda.

1. Buat fungsi pemroses yang menerima teks, referensi `InferenceStats`, dan `GenerationCallbacks`, lalu mengembalikan jawaban lengkap.
2. Kirim potongan teks melalui `on_token` dan jumlah token prompt melalui `on_prompt_ready` jika callback terpasang. Hormati `abort_signal` dan isi statistik setelah inferensi.
3. Buat `ChatCLI` dengan informasi aplikasi, fungsi pemroses, dan penangan perintah. Panggil `set_context_size()`, lalu `run()`.

Setelah membangun agen, jalankan `./build/apps/agent/simulacrum-agent config/llm.machina.json` di terminal interaktif. Gunakan `/clear` untuk mengosongkan riwayat sesi dan `/quit` untuk keluar. Untuk terminal tanpa dukungan Curses interaktif, gunakan mode satu pertanyaan pada bagian Machina.

## Memoria

[Header memoria/memoria.hpp](memoria/include/memoria/memoria.hpp) · [Tes penyimpanan](memoria/tests/test_memoria_facade.cpp) · [Arsitektur](memoria/docs/ARCHITECTURE.md)

`MemoriaStore` mengoordinasikan skema, penyimpanan, indeks leksikal dan vektor, serta pemeringkatan hasil. Skema menentukan apakah data bersifat sementara di RAM, dipertahankan di RAM dengan salinan persisten, dimuat saat dibutuhkan, atau diarsipkan. Rekaman dan indeks pencarian memiliki fungsi berbeda. Saat mencadangkan data, sertakan penyimpanan rekaman asli.

Contoh pencarian leksikal tanpa model embedding. Siapkan direktori kosong yang dapat ditulis dan sertakan `<stdexcept>`.

```cpp
using namespace simulacrum::memoria;
MemoriaConfig cfg;
cfg.storage_dir = "./memoria-demo";
cfg.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
MemoriaStore store;
if (!store.open(cfg, nullptr).ok()) throw std::runtime_error("Gagal membuka Memoria");
auto data = store.add("atomic.fact", {
    {"llm_content", {{"text", "Simulacrum memakai CMake."}}}
});
if (!data.ok()) throw std::runtime_error("Gagal menyimpan fakta");
RecallRequest q;
q.query_text = "Simulacrum";
auto hasil = store.recall(q);
```

Periksa `hasil.ok()` sebelum membaca `hasil.value.hits`. Hasil kosong dapat berarti kueri tidak cocok. Untuk pencarian vektor dengan Machina, aktifkan `MEMORIA_BUILD_EMBEDDING_ADAPTERS`, tautkan `Simulacrum::Memoria`, dan ikuti [contoh adaptor](memoria/tests/test_machina_embedding_adapter.cpp).

## Consilium

[Header consilium/consilium.hpp](consilium/include/consilium/consilium.hpp) · [Contoh definisi dan pemulihan agenda](consilium/tests/test_consilium_facade.cpp)

`ConsiliumCoordinator` menghubungkan Intentio dan Voluntas. Intentio mencocokkan masukan dengan pola pada paket aturan. Aturan emisi dapat membaca keadaan agenda sesi dan menghasilkan niat tindakan. Voluntas mendaftarkan tindakan tersebut sebagai item agenda. Aplikasi tetap bertanggung jawab menjalankan tindakan yang dipilih.

1. Gunakan `parse_pipeline_definitions` untuk membaca definisi gerbang, paket, pola, dan aturan emisi. Buat `shared_ptr<intentio::IntentPipeline>` seperti fungsi `pipeline()` pada contoh.
2. Pilih `InMemoryAgendaStore` untuk sesi sementara atau `persistent` untuk memulihkan agenda setelah proses dimulai ulang.

```cpp
using namespace simulacrum::consilium;
auto koordinator = ConsiliumCoordinator::persistent(pipeline(), "./agenda-demo");
TurnInput input;
input.session_id = "sesi-1";
input.correlation_id = "giliran-1";
input.now_ms = 100;
input.query.text = "hi";
auto hasil = koordinator.process_turn(input);
```

3. Periksa `hasil.intentio_result.ok()`. Dengan aturan contoh, `hi` memicu satu tindakan `reply`. Ambil ID dari `dispatched_intentions` setelah memeriksa ukurannya. Baca `voluntas_snapshot.open_items_count` untuk jumlah agenda terbuka sesi itu.

Agenda persisten berada di `voluntas/agenda.sqlite` di bawah direktori yang diberikan. Gunakan ID sesi berbeda untuk percakapan terpisah. Jika tidak ada tindakan, periksa pola dan syarat emisi pada paket aktif.

## Persona

[Header persona/persona.hpp](persona/include/persona/persona.hpp) · [Panduan konfigurasi](persona/README.md) · [Tes waktu dan emosi](persona/tests/test_persona.cpp)

Satu objek `Persona` mewakili satu sesi. Registri mendefinisikan emosi dan sifat yang tersedia. Profil menentukan sifat kepribadian. Model PAD-V melacak rasa senang, tingkat aktivasi, dominasi, dan kewaspadaan. Emosi berubah mengikuti waktu dan impuls yang diberikan aplikasi.

```cpp
using namespace simulacrum::persona;
Config cfg;
cfg.registry_path = "config/persona/emotions.json";
cfg.trait_registry_path = "config/persona/traits.json";
cfg.profile_path = "config/persona/profiles/analytical.json";
Persona sesi(cfg);
sesi.stimulate({{"joy", 0.8}, {"fear", 0.6}});
auto keadaan = sesi.state();
auto kewaspadaan = keadaan.emotion.vigilance;
```

Kirim impuls sekali per kejadian. Gunakan `state()` untuk membaca salinan keadaan tanpa mengulang impuls. ID asing, abstrak, berulang dalam satu batch, atau intensitas di luar rentang 0–1 memicu `std::invalid_argument`. Untuk tes yang dapat diulang, pasang jam monotonik melalui `Config::clock`.

## Nexus

[Header nexus/nexus.hpp](nexus/include/nexus/nexus.hpp) · [Contoh komunikasi lengkap](nexus/tests/test_nexus_facade.cpp) · [Arsitektur](nexus/docs/ARCHITECTURE.md)

`NexusHub` menghubungkan endpoint berdasarkan identitas, peran, dan langganan. Pesan dibungkus dalam `IoEnvelope`. Transport dapat berjalan dalam satu proses, melalui subproses, atau soket Unix. Penjadwal menangani peristiwa waktu. Jembatan MCP menghubungkan alat yang memakai protokol tersebut.

Untuk mencoba komunikasi dalam satu proses, ikuti urutan pada tes.

1. Buat `NexusHub` dan `NexusHubConfig`. Pastikan `hub.start(config).ok()` sebelum mendaftarkan endpoint.
2. Buat pasangan dengan `create_in_process_transport_pair({64, false})`. Pasang penangan pada `endpoint_side` lalu panggil `open()` pada sisi itu.
3. Isi `EndpointCapabilities` dengan ID unik, peran `EndpointRole::UserIo`, dan langganan `chat/*`. Sambungkan sisi host melalui `hub.attach_in_process(caps, pair.host_side)`.
4. Gunakan `subscribe` untuk menerima pesan dan `publish` untuk mengirim peristiwa. Untuk permintaan dengan balasan, daftarkan endpoint alat terlebih dahulu, lalu gunakan `call_tool`.
5. Panggil `hub.stop()` sebelum objek yang dirujuk callback dihancurkan.

Jika hanya tes Unix gagal saat membuka listener, periksa izin membuat soket lokal di direktori sementara dan pembatasan sandbox. Pengujian dalam satu proses tidak mencakup izin ini.

## TTS Expressive

[Header tts-expressive/tts_engine.hpp](tts-expressive/include/tts-expressive/tts_engine.hpp) · [Program CLI](tts-expressive/examples/tts_cli.cpp) · [Tes](tts-expressive/tests/test_tts_expressive.cpp)

`ExpressiveTtsEngine` menerima `SpeakRequest`. Perencana prosodi memecah teks menjadi klausa dan menafsirkan penanda emosi. Mesin memeriksa cache audio, menyintesis bagian yang belum tersedia, lalu dapat mengirim audio ke pemutar.

```sh
cmake --build build --target tts-cli -j 3
./build/modules/tts-expressive/tts-cli --text "[cheerful] Selamat pagi! [serious] Rapat dimulai."
```

CLI mematikan speaker secara bawaan dan memakai `./tts_cache`. Periksa mode yang dicetak. `MOCK` berguna untuk memeriksa alur tanpa model. Untuk suara VITS, konfigurasikan `TTS_EXPRESSIVE_ENABLE_SHERPA=ON`, sediakan pustaka Sherpa ONNX dan ONNX Runtime, lalu bangun ulang CLI. Sesuaikan jalur berikut dengan paket model.

```sh
./build/modules/tts-expressive/tts-cli --model model.onnx --tokens tokens.txt \
  --data espeak-ng-data --text "Selamat pagi." --speaker
```

Pastikan mode `SHERPA-VITS` aktif dan perangkat audio tersedia. Gunakan `--no-cache` untuk mengukur sintesis tanpa cache. Bandingkan jumlah klausa, hit dan miss cache, waktu hingga audio pertama (TTFA), serta rasio waktu pemrosesan terhadap durasi audio (RTF). Dalam C++, periksa hasil `initialize(cfg, err)` sebelum memanggil `speak(req)`.
