# Pipeline intent Contextus dan Discretio

Target CMake `Simulacrum::ContextusRuntime` menyediakan strategi `Native` (default) dan `Discretio`. Keduanya memakai Consilium dan Memoria. Pilih per profil melalui API C++17. Runtime tidak memerlukan Python, proses eksternal, CSV atau berkas benchmark.

## Contoh pemakaian

Contoh dijalankan dari root Simulacrum. Aplikasi menyediakan `embedder` yang sudah diinisialisasi menggunakan `config/embedding.machina.json` serta callback `generate` dengan tipe `Runtime::Generate`.

```cpp
using namespace simulacrum;
using namespace contextus;
Profile profile;
profile.name = "assistant";
profile.token_budget = 2048;
profile.memoria_storage_dir = "./data/assistant";
profile.intent_phase = Phase::Both;
profile.memoria_enabled = false;
profile.sources = {{"intent", 5, IntentBinding{"assistant", "chat.intent", "intent"}}};
profile.pipeline = {IntentStrategy::Discretio,
                    "modules/contextus/models/discretio.json", "chat.negative"};

memoria::MemoriaConfig config;
config.schema_paths = {"modules/contextus/models/discretio.schema.json"};
config.sector_namespaces["intent"] = "intentio";
config.sector_namespaces["contrast"] = "intentio";
Runtime runtime(profile, config, {}, embedder);
Contextus context;
IntentSession session;
auto result = runtime.run_turn(context, 1, "Siapa ketua proyek Melati?", generate, session);
```

- Pakai satu `IntentSession` untuk satu percakapan dan urutkan pemanggilan per sesi. Reset dengan `session = {}`. Overload tanpa sesi hanya mempertahankan state dalam satu giliran. Jika callback atau assembly gagal, state sesi tetap seperti sebelum giliran.
- `input_intents` dan `output_intents` memuat seluruh keputusan yang diterima sebelum batas token dan jumlah entry, diurutkan dari skor tertinggi. Elemen pertama ialah primary. Daftar kosong berarti tidak ada intent diterima atau fase tidak dijalankan. `recovered` menandai pemulihan E25. Skor adalah skor dasar E18, bukan probabilitas terkalibrasi.
- `intent_enabled` dan `intent_phase` mengendalikan pengenalan dan pembaruan state. `memoria_enabled` mengatur recall umum secara independen. Untuk mengaktifkan recall, tambahkan schema memori dan SourceRule dengan `use_memoria=true`. Urutan source mengatur posisi hasil dalam context.
- Mode Native tetap menerima definisi aplikasi. Discretio versi 1 memakai satu binding keluaran dan definisi dari bundle. Jangan memasukkan definisi kedua ke konstruktor. Sesuaikan jalur model dan schema saat mendistribusikan aplikasi.

## Data dan batas kompatibilitas

[Schema contoh](../models/discretio.schema.json) memerlukan dua sektor eksklusif dengan template berbeda dalam satu store. Keduanya harus dikhususkan untuk evidence dan diberi namespace intentio. Runtime mengisi sektor kosong saat pertama dibuka melalui upsert_group, sehingga diperlukan akses tulis saat inisialisasi. Isi sektor yang sudah ada diperiksa terhadap metadata record model. Tidak ada migrasi otomatis, dan pengisian dua sektor bukan satu transaksi. Gunakan sektor khusus baru bila contoh lama berbeda. Jangan menimpa schema aplikasi yang sudah ada.

[Bundle versi 1](../models/discretio.json) memuat definisi whole, clauses dan dialogue, contoh positif dan negatif, serta bobot E25, E3 dan E5. Identitas yang diperiksa adalah nama model, dimensi 768 dan normalisasi. Gunakan model dan prompt embedding eksperimen karena kesesuaian ketiga field tidak menjamin kesamaan bobot. Kunci mengikuti pasangan ask_TOPIC dan give_TOPIC. Bundle ini dilatih untuk code, lead, place dan time. Mengganti domain atau act memerlukan validasi dan kalibrasi baru. Input diseragamkan ke huruf kecil ASCII. Teks kosong tidak mengubah state.

Keempat recognizer berjalan pada runtime yang sama. State sebelum fase dipakai untuk fitur fusion, lalu aturan dialogue E0 memperbarui pending dan focus untuk fase berikut. Skor dasar adalah hasil kali skor act dan topic. Lima kandidat teratas menurut kemiripan positif dipertimbangkan. Untuk kandidat di bawah ambang E18, kedua scorer E3 dan E5 harus menerima dan skor positif harus melampaui skor negatif. Semua entry akhir tetap melalui IntentProvider dan aturan assembly biasa.

## Pengujian

Aktifkan Machina llama.cpp dan target adapter Memoria. Jalankan CTest dengan CONTEXTUS_EMBEDDING_CONFIG menunjuk config embedding absolut. Untuk tes live LLM tetapkan juga CONTEXTUS_LLM_MODEL. Tes Discretio menggunakan store sementara. Untuk membandingkan pengenalan nyata dengan [prediksi referensi E25](natural/fusion/README.md), jalankan dari modules/contextus/tests dengan BIN menunjuk executable contextus-discretio-tests. Python hanya digunakan untuk mengirim kasus dan memverifikasi hasil.

```sh
for group in old cross benchmark; do
  python3 -B check_discretio.py "$BIN" ../models/discretio.json "$group" || exit 1
done
```

Replay memakai teks arsip yang sudah dibersihkan. Setiap ujaran diproses pada fase aslinya, dengan string kosong pada fase lain. Pemeriksaan mencakup himpunan intent dan primary sebelum membandingkan akurasi dengan label manusia. Kesamaan terhadap E25 mengukur kesetaraan implementasi.
