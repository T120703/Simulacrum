# Taksonomi emosi Persona

[Registry JSON](../../config/persona/emotions.json) memuat 48 ID konkret dalam 12 keluarga. Angka PAD, waktu peluruhan, dan koefisien kewaspadaan merupakan rancangan awal untuk simulasi. Belum ada kalibrasi empiris.

## Memilih stimulus

- Pilih ID paling spesifik yang cocok dengan kejadian. Gunakan fear untuk ancaman langsung, anxiety untuk risiko yang belum pasti, atau dread untuk antisipasi peristiwa buruk. Hindari mengirim induk dan turunan untuk satu reaksi yang sama karena keduanya menyumbang ke Vigilance.
- Gunakan kekuatan untuk variasi intensitas. Kirim fear dengan kekuatan 0.95 pada sesi baru untuk memperoleh label terror. Ambang diterapkan pada aktivasi akhir setelah modulasi, habituasi, dan akumulasi.
- Untuk campuran, kirim beberapa ID dalam satu batch. Saat berpisah setelah berhasil mencapai tujuan, joy dan sadness dapat aktif bersama. Setiap komponen meluruh secara mandiri.
- surprise hanya template. Pilih positive_surprise atau negative_surprise ketika valensinya diketahui. Kejutan netral belum memiliki ID konkret.
- Gunakan id sebagai kunci Consilium. family mengelompokkan ID, sedangkan intensity_label berubah seiring waktu. Snapshot memuat semua ID konkret, termasuk yang nol dengan label kosong.

## Membaca tabel

PAD berisi arah sebelum normalisasi. τ adalah waktu dalam detik hingga aktivasi tersisa sekitar 37% tanpa impuls baru. M memodulasi sensitivitas dari Vigilance sebelumnya. C adalah kontribusi impuls baru terhadap Vigilance. Setiap angka di depan label merupakan batas bawah inklusif untuk aktivasi positif.

Lima ID awal mempertahankan urutan dan parameter dinamikanya. joy, relief, dan anger kini memiliki label rendah dan tinggi khusus. Semua kategori menggunakan sensitivitas dasar 1 dan habituasi global. Nilai dalam tabel sudah memperhitungkan pewarisan.

## joy

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `joy` | — | 4, 3, 1 | 15 | -0.1 | -0.2 | 0 delight · 0.3 joy · 0.8 elation |
| `excitement` | joy | 4, 5, 2 | 10 | -0.05 | 0.05 | 0 eagerness · 0.3 excitement · 0.8 exhilaration |
| `amusement` | joy | 4, 3, -1 | 8 | -0.1 | -0.15 | 0 mild_amusement · 0.3 amusement · 0.8 hilarity |
| `playfulness` | joy | 3, 4, 1 | 18 | -0.1 | -0.1 | 0 lightheartedness · 0.3 playfulness · 0.8 exuberant_playfulness |

- **joy** — Gembira atas pengalaman menyenangkan.
- **excitement** — Bersemangat menghadapi pengalaman menarik.
- **amusement** — Terhibur oleh sesuatu yang lucu.
- **playfulness** — Dorongan berinteraksi secara jenaka.

## relief

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `relief` | — | 4, -2, 1 | 10 | 0.2 | -0.75 | 0 easing · 0.3 relief · 0.8 profound_relief |
| `contentment` | relief | 5, -3, 2 | 40 | -0.1 | -0.35 | 0 mild_contentment · 0.3 contentment · 0.8 fulfillment |
| `serenity` | contentment | 4, -5, 1 | 65 | -0.15 | -0.55 | 0 calm · 0.3 serenity · 0.8 tranquility |
| `comfort` | relief | 4, -3, -1 | 35 | -0.1 | -0.45 | 0 ease · 0.3 comfort · 0.8 deep_comfort |

- **relief** — Lega setelah tekanan atau ancaman berakhir.
- **contentment** — Merasa cukup dengan keadaan saat ini.
- **serenity** — Kedamaian batin yang bertahan.
- **comfort** — Nyaman karena lingkungan yang mendukung.

## fear

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `fear` | — | -3, 3, -3 | 12 | 0.5 | 0.9 | 0 apprehension · 0.3 fear · 0.7 panic · 0.9 terror |
| `anxiety` | fear | -3, 2, -2 | 45 | 0.5 | 0.75 | 0 uneasiness · 0.35 anxiety · 0.8 severe_anxiety |
| `dread` | anxiety | -4, 2, -3 | 90 | 0.55 | 0.85 | 0 foreboding · 0.3 dread · 0.8 intense_dread |
| `suspicion` | fear | -2, 1, 2 | 60 | 0.6 | 0.8 | 0 doubt · 0.3 suspicion · 0.8 strong_suspicion |
| `insecurity` | anxiety | -3, -1, -4 | 65 | 0.35 | 0.4 | 0 self_doubt · 0.3 insecurity · 0.8 deep_insecurity |

- **fear** — Takut terhadap ancaman langsung.
- **anxiety** — Cemas menghadapi kemungkinan buruk yang belum pasti.
- **dread** — Gentar menghadapi peristiwa buruk yang diperkirakan terjadi.
- **suspicion** — Curiga terhadap motif atau informasi pihak lain.
- **insecurity** — Merasa rentan karena meragukan diri sendiri.

## anger

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `anger` | — | -3, 3, 3 | 9 | 0.15 | 0.35 | 0 irritation · 0.3 anger · 0.8 rage |
| `frustration` | anger | -4, 3, 1 | 22 | 0.2 | 0.4 | 0 impatience · 0.3 frustration · 0.8 intense_frustration |
| `resentment` | anger | -4, -1, 2 | 110 | 0.2 | 0.3 | 0 grievance · 0.3 resentment · 0.8 bitterness |
| `indignation` | anger | -4, 3, 4 | 35 | 0.15 | 0.35 | 0 disapproval · 0.3 indignation · 0.8 outrage |
| `defiance` | anger | -2, 3, 5 | 25 | 0.25 | 0.45 | 0 resistance · 0.3 defiance · 0.8 fierce_defiance |

- **anger** — Marah karena pelanggaran atau ketidakadilan.
- **frustration** — Kesal akibat hambatan berulang.
- **resentment** — Menyimpan kemarahan atas perlakuan lampau.
- **indignation** — Marah karena pelanggaran nilai yang dianggap penting.
- **defiance** — Menentang upaya pihak lain untuk mengendalikan diri.

## trust

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `trust` | — | 4, -1, 2 | 120 | -0.3 | -0.5 | 0 openness · 0.3 trust · 0.8 deep_trust |
| `affection` | trust | 5, 1, -1 | 100 | -0.15 | -0.3 | 0 warmth · 0.3 affection · 0.8 love |
| `gratitude` | trust | 5, 2, -2 | 55 | -0.1 | -0.25 | 0 appreciation · 0.3 gratitude · 0.8 deep_gratitude |
| `admiration` | trust | 4, 3, -3 | 45 | 0.05 | 0.05 | 0 respect · 0.3 admiration · 0.8 awe_of_person |
| `compassion` | affection | 3, -1, -2 | 70 | 0.1 | 0.1 | 0 sympathy · 0.3 compassion · 0.8 deep_compassion |

- **trust** — Yakin pihak lain dapat diandalkan.
- **affection** — Kedekatan dan rasa sayang.
- **gratitude** — Terima kasih atas bantuan pihak lain.
- **admiration** — Kagum terhadap kualitas pihak lain.
- **compassion** — Kepedulian hangat pada pihak yang menderita.

## interest

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `interest` | — | 2, 2, 1 | 24 | 0.1 | 0.2 | 0 mild_interest · 0.3 interest · 0.8 keen_interest |
| `curiosity` | interest | 3, 4, 2 | 25 | 0.1 | 0.4 | 0 inquisitiveness · 0.3 curiosity · 0.8 fascination |
| `anticipation` | interest | 3, 5, 1 | 30 | 0.15 | 0.45 | 0 expectation · 0.3 anticipation · 0.8 eager_anticipation |
| `hope` | anticipation | 4, 1, -2 | 75 | 0.05 | 0.05 | 0 cautious_hope · 0.3 hope · 0.8 strong_hope |

- **interest** — Tertarik mempertahankan perhatian pada topik.
- **curiosity** — Ingin memahami sesuatu yang belum diketahui.
- **anticipation** — Menantikan peristiwa yang diharapkan.
- **hope** — Mengharapkan hasil baik dalam ketidakpastian.

## pride

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `pride` | — | 4, 2, 5 | 50 | -0.05 | -0.1 | 0 self_approval · 0.3 pride · 0.8 intense_pride |
| `confidence` | pride | 4, -1, 5 | 80 | -0.1 | -0.2 | 0 assurance · 0.3 confidence · 0.8 strong_confidence |
| `satisfaction` | pride | 5, -2, 3 | 35 | -0.1 | -0.3 | 0 mild_satisfaction · 0.3 satisfaction · 0.8 deep_satisfaction |
| `triumph` | pride | 4, 5, 5 | 18 | 0.05 | 0.1 | 0 small_victory · 0.3 triumph · 0.8 jubilation |

- **pride** — Bangga atas pencapaian diri.
- **confidence** — Yakin pada kemampuan diri.
- **satisfaction** — Puas karena tujuan tercapai.
- **triumph** — Merasakan kemenangan setelah mengatasi tantangan.

## surprise

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `positive_surprise` | surprise | 2, 5, -2 | 4 | 0.3 | 0.55 | 0 pleasant_startle · 0.3 positive_surprise · 0.8 amazement |
| `negative_surprise` | surprise | -2, 5, -2 | 4 | 0.3 | 0.75 | 0 startle · 0.3 negative_surprise · 0.8 shock |

- **positive_surprise** — Terkejut oleh hasil yang menyenangkan.
- **negative_surprise** — Terkejut oleh hasil yang merugikan.

## sadness

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `sadness` | — | -4, -3, -2 | 45 | 0.05 | 0.05 | 0 melancholy · 0.3 sadness · 0.8 deep_sadness |
| `grief` | sadness | -5, -3, -4 | 180 | 0.05 | 0.1 | 0 sorrow · 0.3 grief · 0.8 profound_grief |
| `loneliness` | sadness | -4, -2, -3 | 120 | 0.1 | 0.15 | 0 isolation · 0.3 loneliness · 0.8 deep_loneliness |
| `disappointment` | sadness | -3, -2, -1 | 35 | 0.05 | 0.1 | 0 letdown · 0.3 disappointment · 0.8 deep_disappointment |
| `hopelessness` | sadness | -4, -4, -5 | 100 | 0.05 | 0.05 | 0 discouragement · 0.3 hopelessness · 0.8 despair |

- **sadness** — Sedih karena keadaan menyakitkan.
- **grief** — Duka karena kehilangan yang berarti.
- **loneliness** — Kesepian karena kurangnya hubungan sosial.
- **disappointment** — Kecewa karena hasil tidak sesuai harapan.
- **hopelessness** — Merasa peluang perbaikan menghilang.

## disgust

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `disgust` | — | -4, 2, 3 | 20 | 0.15 | 0.35 | 0 distaste · 0.3 disgust · 0.8 revulsion |
| `contempt` | disgust | -4, -2, 4 | 60 | 0.1 | 0.15 | 0 disdain · 0.3 contempt · 0.8 deep_contempt |
| `aversion` | disgust | -3, 1, -1 | 40 | 0.2 | 0.45 | 0 reluctance · 0.3 aversion · 0.8 repulsion |

- **disgust** — Jijik terhadap objek atau pengalaman.
- **contempt** — Merendahkan pihak yang dianggap tidak layak.
- **aversion** — Keengganan mendekati sesuatu.

## shame

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `shame` | — | -4, 1, -5 | 60 | 0.25 | 0.35 | 0 self_consciousness · 0.3 shame · 0.8 humiliation |
| `embarrassment` | shame | -2, 3, -3 | 16 | 0.2 | 0.3 | 0 awkwardness · 0.3 embarrassment · 0.8 mortification |
| `guilt` | shame | -4, 1, -2 | 85 | 0.15 | 0.2 | 0 misgiving · 0.3 guilt · 0.8 remorse |
| `regret` | guilt | -4, -2, -1 | 70 | 0.05 | 0.1 | 0 second_thoughts · 0.3 regret · 0.8 deep_regret |

- **shame** — Malu karena penilaian negatif atas diri.
- **embarrassment** — Malu akibat kekeliruan sosial sesaat.
- **guilt** — Merasa bersalah atas dampak tindakan sendiri.
- **regret** — Menyesali pilihan yang telah dibuat.

## envy

| ID | Induk | PAD | τ | M | C | Ambang dan label |
|---|---|---|---:|---:|---:|---|
| `envy` | — | -3, 2, -1 | 45 | 0.15 | 0.25 | 0 mild_envy · 0.3 envy · 0.8 intense_envy |
| `jealousy` | envy | -4, 4, -2 | 55 | 0.35 | 0.65 | 0 possessiveness · 0.3 jealousy · 0.8 intense_jealousy |
| `inferiority` | envy | -3, -2, -4 | 70 | 0.2 | 0.25 | 0 inadequacy · 0.3 inferiority · 0.8 deep_inferiority |

- **envy** — Menginginkan keunggulan yang dimiliki pihak lain.
- **jealousy** — Cemburu karena hubungan penting terasa terancam.
- **inferiority** — Merasa kurang berharga saat membandingkan diri.
