# Persona PAD-V

Modul C++17 untuk satu sesi. Hubungkan target CMake `Simulacrum::Persona`.
Build mandiri memerlukan paket CMake nlohmann_json. Build proyek menggunakan
dependensi JSON yang sudah tersedia.

## Migrasi dari step()

```cpp
#include <persona/persona.hpp>

simulacrum::persona::Config config;
// Opsional jika dijalankan dari lokasi lain setelah deployment.
config.registry_path = "config/persona/emotions.json";
config.trait_registry_path = "config/persona/traits.json";
config.profile_path = "config/persona/profiles/analytical.json";
simulacrum::persona::Persona session(config);
session.stimulate({{"joy", 0.8}, {"fear", 0.6}});
const auto snapshot = session.state();
const auto curiosity = snapshot.personality.traits.at("curiosity");
const auto vigilance = snapshot.emotion.vigilance;
```

- Buat instance baru untuk sesi baru. Hanya stimulate dan state yang menjadi
  operasi runtime. Keduanya diserialisasi per instance.
- Impuls berlaku sekali, tanpa durasi. Batch memakai nilai vigilance pra-impuls
  yang sama. ID tak dikenal, abstrak, duplikat, atau kekuatan di luar [0,1]
  termasuk NaN memicu std::invalid_argument tanpa mengubah sesi. Batch kosong
  atau seluruh kekuatan nol tidak berpengaruh.
- Waktu mengikuti steady_clock. Untuk uji deterministik, isi Config::clock
  dengan fungsi yang mengembalikan steady_clock::time_point monotonik.
  Waktu mundur memicu std::logic_error. timestamp_ms dihitung sejak konstruksi.
- Snapshot merupakan salinan lengkap termasuk semua kategori konkret bernilai
  nol, sesuai urutan deklarasi. Gunakan ID untuk identitas lintas revisi.
  registry_revision merupakan sidik konfigurasi 64-bit dari JSON yang diparsing.
  Memuat file baru memerlukan instance baru. Sesi yang sudah berjalan tidak berubah.
- intensity_label kosong saat intensitas nol. Pada nilai positif, ambang tertinggi
  yang tidak melebihi intensitas berlaku, dengan fallback ke label atau ID.
  Label intensitas tidak mendaftarkan ID stimulus.

## Registry versi 1

Lihat [taksonomi emosi](TAXONOMY.md) untuk ID stimulus, keluarga, arah PAD, dan ambang label.

File default berasal dari config/persona/emotions.json di pohon sumber saat
build. Tentukan registry_path saat mendistribusikan library. Tambahkan objek
ke array emotions, misalnya berikut ini untuk konfigurasi bawaan.

```json
{
  "id": "dread",
  "extends": "anxiety",
  "pad": {"offset": [0, -0.1, 0]},
  "dynamics": {"decay_seconds": {"multiply": 2}},
  "habituation": {"minimum": 0.5},
  "intensity_labels": [{"min": 0, "label": "dread"}]
}
```

Dread mewarisi anxiety dan fear dengan peluruhan 90 detik. Impuls dread tidak
mengaktifkan leluhurnya. Definisi induk boleh muncul setelah turunannya.
Gunakan abstract=true untuk template tanpa slot aktivasi. Setidaknya satu
kategori konkret wajib tersedia.

- Urutan resolusi mengikuti nilai bawaan, defaults, leluhur, lalu turunan.
  ID, label, description, abstract dan extends bersifat lokal. Family mengikuti
  induk atau ID akar kecuali diubah. Daftar intensity_labels diganti utuh
  jika diberikan. Ambang min harus meningkat ketat dalam [0,1].
- Parameter numerik mendukung nilai langsung atau tepat satu operasi
  {"add": n}, {"multiply": n}, {"reset": true}. Reset kembali ke defaults.
  expression.tags menerima array pengganti atau objek remove dan append
  berisi array string. Penghapusan dilakukan lebih dulu.
- pad.direction dinormalisasi. pad.offset ditambahkan ke arah unit induk lalu
  dinormalisasi dan tidak boleh melintasi hemisfer. P=0 belum didukung.
- dynamics.sensitivity minimal 0, decay_seconds positif. Nilai bawaan 1 dan 15.
  vigilance.modulation dan contribution dalam [-1,1], bawaan 0.
  habituation.enabled, rate, minimum, window_seconds memiliki nilai bawaan
  true, 0.55, 0.2, 10. Rate dan window nonnegatif, minimum dalam [0,1].
  Habituasi berlaku untuk pengulangan kekuatan identik pada ID yang sama.
- Registry valid dibagikan sebagai data immutable. File tidak terbaca memicu
  std::runtime_error. Skema, referensi atau nilai tidak valid memicu
  std::invalid_argument.

## Dinamika

Kekuatan dikalikan sensitivitas global dan kategori, modulasi serta habituasi.
Kontribusi baru Q mengubah vigilance menuju 1 atau 0 dengan fraksi
1−exp(−k·min(1,|Q|)), k=0.8 untuk kenaikan dan 0.9 untuk penurunan.
Pemulihan menuju baseline hanya berjalan selama waktu nyata yang berlalu.

Aktivasi meluruh eksponensial. Setiap hemisfer menggunakan radius target
maksimum dan arah jumlah berbobot. Coherence merupakan panjang jumlah
berbobot dibagi total aktivasi, atau nol saat kosong. Intensitas titik
mengikuti panjang posisi aktual. Pegas menggunakan Euler semi-implisit
120 Hz. Pembacaan hanya menyimpan frame penuh, sisa waktu dihitung pada
salinan agar polling tidak mengubah lintasan. Jeda panjang bisa membutuhkan
banyak langkah saat API dipanggil kembali.

Rentang Config mengikuti simulator. Baseline 0–1, sensitivity 0–2, recovery
0.01–0.30 per detik, mass 0.5–3, spring 4–100, damping_ratio 0.15–2.

## Profil permanen dan trait dinamis

`state()` sekarang mengembalikan `PersonaState`. Pemakai lama perlu mengganti
`snapshot.emotions` menjadi `snapshot.emotion.emotions` dan melakukan hal
serupa untuk seluruh field EmotionalState. `snapshot.personality` menyimpan
profile_id, profile_revision dan map traits berdasarkan ID. Salinan snapshot
tetap valid setelah sesi berakhir. Tidak ada aktivitas emosi otomatis dari trait.

Jika path kosong, modul membaca [traits.json](../../config/persona/traits.json)
dan [default.json](../../config/persona/profiles/default.json) dari pohon sumber
saat build. Sertakan ketiga jenis konfigurasi saat deployment dan tentukan
path masing-masing. Profil analytical, expressive, stoic dan lam adalah contoh
yang belum dikalibrasi. Nilai 0.5 netral untuk setiap trait bawaan.

### Profil Lam dan jenis trait

Pilih `config.profile_path = "config/persona/profiles/lam.json";` sebelum
konstruksi. [Lam](../../config/persona/profiles/lam.json) mewarisi default
agar composure dapat mengatur massa dan redaman tanpa override fisika
analytical. Pengali decay curiosity 1.25 mempertahankan rasa ingin tahu.
Pengali sensitivitas trust 0.45 mengimbangi pengaruh warmth pada keluarga
trust tanpa mengurangi affection dan compassion.

Kedua jenis trait memakai nilai 0–1 dan muncul dalam
`snapshot.personality.traits` berdasarkan ID.

- `affective` memerlukan array effects berisi minimal satu pemetaan.
  Definisi lama tanpa type tetap dibaca sebagai affective.
- `descriptive` boleh menghilangkan effects atau menggunakan array kosong.
  Contoh `{"id":"social_reserve","type":"descriptive","default":0.5}`.
  Jenis yang tidak dikenal dan efek pada trait deskriptif ditolak.

Social reserve, independence, humility dan vulnerability aversion tersedia
bagi Consilium sebagai konteks perilaku. Tidak ada penyaringan emosi, pemilihan
sampel Memoria, atau aturan ucapan tsundere di Persona. Menambahkan trait
mengubah profile_revision seluruh profil karena revisi mencakup registry trait.

### Menambah trait

Tambahkan entri berikut ke array traits dalam registry versi 1.

```json
{
  "id": "sociability",
  "default": 0.5,
  "effects": [
    {"target": "emotion.playfulness.sensitivity", "coefficient": 0.4},
    {"target": "family.trust.decay", "coefficient": 0.2}
  ]
}
```

Setiap efek mengalikan parameter dengan exp(coefficient × (2 × nilai − 1)).
Nilai trait wajib 0–1 dan koefisien −10 hingga 10. Target yang didukung:

- global, positive, negative diikuti titik dan sensitivity, decay, mass,
  spring atau damping_ratio.
- family.ID atau emotion.ID diikuti titik dan sensitivity atau decay.
  Gunakan optional=true jika target boleh absen pada registry emosi kecil.
- vigilance diikuti titik dan baseline, recovery_rate, sensitivity,
  attack_rate, release_rate atau modulation_gain.

### Membuat profil

Simpan contoh ini di sebelah analytical.json setelah mendaftarkan sociability.

```json
{
  "schema_version": 1,
  "id": "researcher",
  "extends": "analytical",
  "traits": {"sociability": 0.65, "curiosity": 0.95},
  "temperament": {"negative": {"sensitivity": 0.8, "decay_multiplier": 0.9}},
  "family_modifiers": {"interest": {"sensitivity_multiplier": 1.1}},
  "emotion_modifiers": {"curiosity": {"decay_multiplier": 1.3}},
  "vigilance": {"baseline": 0.4, "recovery_rate": 0.07}
}
```

Induk dibaca dari berkas ID.json dalam direktori yang sama. Anak mengganti
hanya field yang disebutkan. ID profil dan trait menerima huruf ASCII, angka,
tanda hubung dan garis bawah. Siklus, ID tidak dikenal dan nilai tidak valid
menggagalkan konstruksi. Revisi profil dihitung dari hasil pewarisan dan
registry trait. Revisi emosi tetap terpisah. Config dasar milik pemanggil
tidak termasuk dalam kedua sidik konfigurasi tersebut.

Saat konstruksi, efek trait diterapkan pada nilai dasar Config. Nilai fisika
eksplisit di temperament dan nilai vigilance eksplisit mendapat prioritas
akhir. Mass, spring, damping_ratio, baseline dan recovery memakai batas
simulator. Attack dan release awal 0.8 dan 0.9. Vigilance sensitivity
mengalikan kontribusi impuls sebelum saturasi, modulation_gain mengalikan
pengaruh kewaspadaan pada sensitivitas emosi. Keduanya mulai dari 1.
Keempat parameter tersebut dibatasi 0–10.

Pengali sensitivitas dan decay dari trait, polaritas, keluarga dan kategori
dikalikan bersama. Masing-masing pengali eksplisit menerima 0–10 untuk
sensitivitas dan 0.01–10 untuk decay. Produk profil dibatasi 0–4 dan 0.01–100
sebelum diterapkan ke definisi emosi. Config.sensitivity tetap berlaku global.
Perubahan berkas hanya berlaku pada sesi baru. Keputusan kognitif dan
realisasi ekspresi bahasa berada di luar modul ini.
