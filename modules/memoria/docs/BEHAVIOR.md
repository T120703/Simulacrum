# Kontrak perilaku Memoria v1

[Schema](../submodules/primitives/schema-registry/behavior.json) menambahkan
sector `behavior` dan dua template konkret ke registry bawaan Memoria.
Jika aplikasi memasang `schema_paths` sendiri, sertakan berkas ini bersama
schema yang menyediakan `memory.root`. Hindari memuat definisi yang sama dua kali.
[Contoh Lam](../examples/behavior_lam.json) memuat tiga pola dan dua contoh.
Berkas contoh adalah data uji, tidak otomatis diimpor ke penyimpanan pengguna.

## Record

Gunakan `store.add("behavior.pattern", payload)` atau
`store.add("behavior.exemplar", payload)`. Payload berisi dua objek,
`metadata` dan `llm_content`. Memoria mengisi `system` termasuk memory_id.
Kunci profile_id dan language wajib untuk kedua template. Gunakan ID logis
yang stabil di seluruh revisi, misalnya lam.indirect_concern.

| Isi | Pattern | Exemplar |
|---|---|---|
| Metadata wajib lain | pattern_id, family, strategy | exemplar_id, primary_pattern |
| Konten wajib | name, situation, description, expression | situation, input, response |
| Teks untuk embedding | situation dan description | situation dan input |
| emotion | kondisi per ID | intensitas acuan per ID dalam [0,1] |
| secondary_patterns | tidak berlaku | peta ID ke bobot dalam (0,1], default kosong |
| cooldown_turns | default 2 | opsional, gunakan nilai pola jika absen |

Metadata opsional bersama mencakup situation_tags, required_tags, blocked_tags,
personality, pad, vigilance dan base_weight (default 1, minimal 0).
tone adalah array string pada llm_content. Gunakan situation_tags sebagai
petunjuk retrieval. Consilium memeriksa required_tags dan blocked_tags
sebelum pemeringkatan. Riwayat pemakaian tetap per sesi di luar record.

Contoh kondisi pada metadata pattern:

```json
{
  "personality": {"social_reserve": {"min": 0.7, "weight": 1.5}},
  "emotion": {"anger": {"max": 0.35, "required": true}},
  "pad": {"negative.arousal": {"min": -0.5, "max": 0.8}},
  "vigilance": {"max": 0.8}
}
```

Kondisi memakai min dan/atau max inklusif, weight positif (anggap 1 jika
absen), dan required boolean (anggap false). Rentang dasar 0–1. Sumbu PAD
pleasure, arousal, dominance memakai −1 hingga 1. intensity dan coherence
memakai 0–1. Awali kunci PAD dengan positive. atau negative. Gunakan ID
trait dan kategori dari snapshot Persona, termasuk trait deskriptif. Dimensi
yang tidak disebutkan tidak ikut dihitung. Memoria tidak memuat registry Persona.

## Hubungan dan pencarian

```json
{
  "primary_pattern": "lam.indirect_concern",
  "secondary_patterns": {
    "lam.practical_care": 0.8,
    "lam.proud_assertion": 0.45
  }
}
```

Primary menentukan strategi utama. Secondary hanya memberi nuansa pada
strategi yang lolos syarat utama. Jangan mempromosikan secondary sebagai
pengganti primary yang ditolak. Bobot secondary adalah kekuatan dukungan
independen, bukan probabilitas. ID primer dilarang muncul kembali dalam peta.

Kontrak penulis data untuk menjaga konsistensi lintas-record:

1. Validasi keunikan ID logis per profil dan bahasa. Resolusi semua referensi
   harus menuju pattern aktif dengan profil dan bahasa yang sesuai.
2. Simpan pattern terlebih dahulu dan catat pemetaan ID logis ke memory_id.
3. Simpan exemplar, lalu panggil `store.link(exemplar_memory_id, pattern_memory_id, RelationType::Supports)`
   untuk primer dan setiap sekunder. Metadata menyimpan peran serta bobot.
   Graph hanya mempercepat penelusuran. Periksa hasil setiap operasi.
4. Ketika merevisi record, selaraskan link terhadap memory_id aktif. Jangan
   gunakan kandidat dengan referensi yang hilang atau tidak konsisten.

Schema memvalidasi satu payload. Pengecekan referensi, keunikan antar-record
dan sinkronisasi link merupakan tugas pengimpor. Tidak ada trigger otomatis.

Untuk pencarian gunakan SearchQuery dengan sectors={"behavior"}, template_ids,
dan kunci filter lengkap metadata.profile_id, metadata.language serta
metadata.primary_pattern. Filter ini diterapkan di indeks vektor. Pencarian
leksikal (termasuk fallback atau merge) tidak menerapkan SearchQuery.filters.
Periksa kembali profil, bahasa, ID primer dan bobot sekunder setiap hit
sebelum ranking. Untuk filter ketat di indeks, nonaktifkan fallback dan
merge leksikal. Jika hanya tersedia indeks leksikal, ambil kandidat tambahan
sebelum menyaring metadata.
Telusuri Supports satu hop incoming dari pattern untuk menemukan seluruh
exemplar terkait, kemudian baca metadata untuk menentukan perannya. Gunakan
arah outgoing dari exemplar untuk menemukan pattern. Consilium perlu
membaca llm_content kandidat terpilih secara eksplisit. Aktivasi manual,
pinned=false dan inject_to_llm=false mencegah rendering langsung sebagai
memori percakapan. Jangan sertakan sector behavior dalam pencarian umum
jika pemanggil menggunakan hasil mentah.

## Komposisi ekspresi

Pattern dapat menyertakan `dimensions` berisi rentang target lunak per dimensi
dan `expression_regulation` per ID emosi. Mode preserve dan suppress hanya
memerlukan mode. Attenuate mengurangi proporsi amount, amplify mengalikan
intensitas dengan 1 + amount, simulate menetapkan intensitas sebesar amount.
Nilai amount berada dalam [0,1]. Substitute memindahkan intensitas ke target.
Semua mode ditulis dengan huruf kecil. Exemplar dapat mencatat
`expressed_emotion` sebagai peta intensitas ekspresi referensi.

Template `behavior.compatibility` memakai source dan target berupa ID.
source_kind dan target_kind masing-masing memilih pattern atau family.
Relation mendukung reinforces, complements, neutral, conflicts dan excludes.
Aturan berlaku searah kecuali symmetric diaktifkan. Excludes selalu berlaku
dua arah. Rentang state pada aturan merupakan syarat aktivasi. Aturan lebih
spesifik diutamakan, lalu priority terbesar. Jika masih seri, relasi yang
lebih membatasi menang. composition_hint bersifat opsional.
