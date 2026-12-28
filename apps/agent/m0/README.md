# M0 — Kontrak dan pengukuran RK3588

Verifikasi 25 Desember 2026 pada Orange Pi 5 Pro (device tree rockchip,rk3588s-orangepi-5-pro dan rockchip,rk3588), RAM sistem 8.119.292 KiB, swap aktif. Aplikasi produksi tidak diubah. Semua prompt dan hasil dalam eksperimen ini sintetis.

## Kepemilikan satu giliran untuk M1

Alur aktif [main.cpp](../main.cpp) memakai History → Contextus → Machina → callback ChatCLI. Riwayat diperbarui setelah hasil teks berhasil dan tidak dibatalkan. Callback saat ini langsung meneruskan TextDelta. Jangan aktifkan alat internal pada jalur ini tanpa pemisahan output.

| Urutan | Pemilik perubahan dan kontrak |
|---|---|
| 1. Input | Aplikasi memberi session_id, correlation_id dan waktu logis. ChatCLI menangani pengiriman serta abort. Aplikasi mengelola riwayat per percakapan dan deduplikasi kejadian. |
| 2. Afek | Pemanggil memetakan kejadian ke stimulus yang disetujui sekali. Persona mengubah keadaan melalui stimulate dan menyediakan state untuk giliran tersebut. Kebijakan stimulus belum ditetapkan. |
| 3. Intent dan agenda | ConsiliumCoordinator::process_turn memproyeksikan snapshot agenda ke query, menjalankan Intentio, lalu mendispatch emisi dan direktif. Voluntas sendiri mengubah agenda. Periksa dispatch_errors dan hasil direktif sebelum select_next. Jangan mengulang process_turn saat retry inferensi. |
| 4. Ekspresi | Sesudah seleksi intensi, behavior::Session menerima snapshot Persona dan Context. preview tidak melakukan commit. Gunakan akses serial per percakapan. Coordinator belum menjalankan langkah ini otomatis. |
| 5. Konteks | MemoriaStore memegang data pengalaman dan menyediakan recall. Contextus memilih entri, sumber dan anggaran. Pisahkan profil Speaker dan Thinking, sertakan hanya bukti yang diizinkan. |
| 6. Inferensi | Machina memiliki model. Aplikasi memasok seluruh ChatInput dan ID sesi logis. Semua keluaran internal melewati validasi sebelum ada teks publik. |
| 7. Penyelesaian | Aplikasi melaporkan fase yang benar-benar terkirim. Behavior commit satu kali untuk fase tersebut, tanpa commit bila belum terkirim. Aplikasi mencatat hasil, Memoria menerima pengalaman tervalidasi, Voluntas menetapkan status tugas. Kegagalan setelah pengiriman memerlukan rekonsiliasi tanpa mengirim ulang. |

### Batas integrasi yang perlu diputuskan

- [Runtime Contextus](../../../modules/contextus/src/runtime.cpp) membuka store privat dan menjalankan pengenalan intent sendiri. run_turn menyalin IntentSession lalu menggantinya sesudah kedua fase selesai. Ini tidak membatalkan efek pengiriman, stimulus atau agenda. [Behavior](../../../modules/consilium/submodules/behavior/README.md) memerlukan referensi store yang hidup sepanjang sesi.
- Rekomendasi tanpa perubahan API untuk M1 awal adalah satu store milik aplikasi, satu pipeline melalui Coordinator, dan Contextus::assemble_at dengan provider yang memasok hasil yang sudah dihitung. Verifikasi pemetaan skor, fase, dan pemulihan intent lintas giliran sebelum mengklaim setara dengan Runtime. Bila seluruh semantik Runtime wajib dipakai, ajukan injeksi store bersama dan hasil intent ke Runtime untuk persetujuan arsitek. Hindari dua pipeline yang masing-masing mendispatch satu kejadian.
- Aplikasi saat ini tidak menerima bukti fase ekspresi terkirim dari UI. Setujui mekanisme konfirmasi pengiriman parsial sebelum commit ekspresi. Pemulihan snapshot Persona lintas restart dan perubahan kontrak output alat Machina juga perlu spesifikasi tersendiri jika diperlukan. Tidak ada API publik yang diubah pada M0.

## Audit konfigurasi melalui loader aktif

| Berkas di config/ | Hasil |
|---|---|
| llm.machina.json | ModelConfig diterima dan digunakan pada probe. Jalur model relatif terhadap akar proyek. |
| embedding.machina.json | ModelConfig diterima. Uji ini tidak memuat bobot embedding. |
| llm.json, llm_writer.json, embedding.json | Ditolak karena modality hilang. Konversi juga perlu memetakan path, params dan opsi backend. |
| runtime.json, runtime.cognitive_exp.json | Blok engine tidak dibaca oleh load_machina_config. Keduanya menghasilkan sesi default dan cache .cache/simulacrum/session-cache. Petakan ke akar atau machina dan validasi nilai efektif. CLI sekarang mengatur Sequential secara eksplisit. |
| intents.lam.v5.json, intents.tool.v5.json | parse_pipeline_definitions menolak phase_0_preprocess. Siapkan migrasi ke schema aktif dengan gates, packs dan records serta tes kesetaraan sebelum routing M1. |
| memory.json | load_memoria_config membaca storage_dir data/lam/memory. Tidak membuka basis data pengguna. Uji template, sektor, fingerprint dan recall menggunakan data terisolasi sebelum penggunaan nyata. |
| agent.json, agent.cognitive_exp.json | CLI tidak mengonsumsi manifest ini. Referensi model, intent dan runtime lama tidak otomatis diterjemahkan. |

## Reproduksi

Dari akar proyek dengan dependensi RK3588 dan akses DRM. Jalankan inferensi sesudah build agar perebutan sumber daya minimal. Probe konfigurasi melaporkan penolakan per berkas tanpa mengubah berkas lama.

```sh
cmake -S . -B build -DMACHINA_ENABLE_OPEN_RKNPU2=ON
cmake --build build -j2 --target agent-m0-probe agent-m0-configs simulacrum-agent agent-history-tests contextus-runtime-tests consilium_e2e_loop_tests consilium_expression_tests consilium_voluntas_store_tests consilium_voluntas_runtime_tests memoria_engine_e2e_tests persona-tests persona-profile-tests persona-registry-tests machina-core-tests chat-interface-tests contextus-tests
build/apps/agent/agent-m0-probe configs
build/apps/agent/agent-m0-configs
ctest --test-dir build --output-on-failure -R '^(agent-history|contextus(-runtime)?-tests|consilium_(e2e_loop|expression|voluntas_store|voluntas_runtime)_tests|memoria_engine_e2e_tests|persona(-(profile|registry))?-tests|machina_core_tests|chat_interface_tests)$'
build/apps/agent/agent-m0-probe single > build/m0-single.jsonl
build/apps/agent/agent-m0-probe dual > build/m0-dual.jsonl
python3 apps/agent/m0/verify.py build/m0-single.jsonl build/m0-dual.jsonl
```

## Metode dan batas pembacaan

Build Release. Qwen3-4B-W4A8-Mixed-QQQ-Rot-RK3588.rkopen melalui [llm.machina.json](../../../config/llm.machina.json), konteks 8192, thinking_mode disabled, seed 42, empat thread, mask NPU 7. Satu proses per mode, satu Machina Sequential dengan max_concurrency 1. Empat permintaan identik per mode, urutan S/S/S/S atau S/T/S/T. S dan T hanya label session_id. Tidak ada dua model bersamaan. Batas delapan token sengaja memotong jawaban pendek agar pekerjaan kedua mode serupa. Ini uji transport dan latensi, bukan akurasi model.

- first_ms dihitung dari sebelum generate hingga TextDelta pertama yang berisi teks. Ini pendekatan waktu token pertama yang terlihat oleh aplikasi. Cold mencakup lazy load proses baru. Cache berkas OS tidak dikosongkan. Warm memakai median tiga permintaan berikutnya. Selisih median mencakup variasi perangkat dan bukan biaya switching murni.
- peak_rss_kib dari getrusage(RUSAGE_SELF) merupakan puncak RSS proses kumulatif. Bandingkan tepat sesudah empat permintaan. RAM kernel, alokasi DRM/NPU di luar RSS dan penggunaan swap tidak terukur oleh metrik ini.
- [Driver](../../../modules/machina/src/backends/open_rknpu2/open_rknpu2_driver.cpp) mengirim TextDelta dan tidak mendeklarasikan kv_sessions atau state_snapshot. [Pipeline](../../../modules/machina/src/primitive/event_pipeline.cpp) memprioritaskan ID permintaan, menolak reset_session=false tanpa kemampuan KV serta persistent_cache tanpa snapshot. Kirim ulang konteks per giliran. Jangan mengandalkan kelanjutan KV, isolasi dua cache, atau preemption saat prefill.
- Pembatalan menetapkan abort_signal dari callback teks pertama. Ukur waktu hingga generate kembali dan periksa finish_reason. Status operasi success saja tidak cukup untuk menyatakan jawaban selesai. Permintaan recovery memakai ID Speaker sesudah pembatalan Thinking.

## Pemisahan jalur keluaran

Pada permintaan tool, Qwen mengirim tag XML tool_call beserta JSON request_thinking melalui rangkaian text_delta biasa. Tidak ada event khusus tool. Pada permintaan publik terpisah, model mengirim objek JSON dengan type public dan text Empat. Keduanya memakai saluran yang sama.

[verify.py](verify.py) menguji penampungan sampai selesai tanpa meneruskan token. Replay mensyaratkan hasil lengkap identik dengan stream. Hanya objek publik uji yang boleh menghasilkan teks Empat. Permintaan internal uji harus menghasilkan rute internal tanpa teks. Semua pemotongan dua bagian diuji, termasuk tag yang terbelah. Keluaran campuran, kunci duplikat, argumen tak dikenal, keluaran terpotong, pembatalan dan error ditolak. Tidak ada fungsi yang dijalankan.

Bukti ini terbatas pada dua skema uji dengan nilai yang diizinkan secara eksplisit. Untuk M4, pisahkan tahap keputusan internal dari realisasi publik, batasi ukuran buffer selama penerimaan, validasi skema dan izin, serta tahan keluaran yang ambigu. Streaming mentah pada tahap keputusan berisiko membocorkan panggilan. Probe tidak memasang filter produksi atau menguji semua prompt.

## Hasil

Tiga belas tes CTest terpilih lulus tanpa skip. Simulasi routing dan replay dijalankan terpisah. Putaran pertama tumpang tindih dengan pekerjaan build dan tes. Putaran kedua dijalankan setelah pekerjaan itu selesai. Gunakan putaran kedua sebagai acuan awal M8. Ambang performa produk masih memerlukan keputusan arsitek.

| Rekaman | Teks pertama cold (s) | Tiga warm (ms) | Median warm (ms) | Puncak RSS 4 permintaan (MiB) |
|---|---:|---|---:|---:|
| [run1-dual](run1-dual.jsonl) | 93.57 | 1273, 1136, 1156 | 1156.3 | 3144.2 |
| [run1-single](run1-single.jsonl) | 109.64 | 1267, 1033, 1040 | 1040.3 | 3140.0 |
| [run2-dual](run2-dual.jsonl) | 84.78 | 1100, 1072, 1012 | 1071.6 | 3143.3 |
| [run2-single](run2-single.jsonl) | 86.95 | 902, 851, 922 | 901.6 | 3146.8 |

| Putaran dual | Abort hingga kembali (ms) | Teks pertama sesudah abort (ms) | Puncak RSS seluruh proses (MiB) |
|---|---:|---:|---:|
| 1 | 147,3 | 9473,5 | 3376,7 |
| 2 | 152,5 | 2993,7 | 3377,1 |

Pada putaran kedua, median bergantian lebih lambat sekitar 170 ms dengan RSS empat permintaan yang hampir sama. Pemulihan sesudah pembatalan lebih lambat daripada pergantian biasa pada kedua putaran. Sampel ini tidak cukup untuk menetapkan jaminan latensi. Gunakan satu model berumur panjang dan uji beban riwayat realistis sebelum menetapkan batas M2. Tidak ada bukti untuk menjalankan dua instance paralel dari pengukuran ini.

Replay tanpa NPU dari akar repositori menggunakan `python3 apps/agent/m0/verify.py apps/agent/m0/run*.jsonl`. Kedua putaran lulus validasi panggilan internal dan keluaran publik. M0 selesai untuk cakupan verifikasi. Migrasi intent, pemilihan pemilik store dan konfirmasi pengiriman tetap menjadi pekerjaan integrasi M1.
