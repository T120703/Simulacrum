# Arsip aplikasi dan modul generasi pertama

Sumber aplikasi lama berada di `apps/agent-app/` relatif terhadap folder ini.
Dependensinya berada di `modules/`, meliputi `memory`, `intent-engine`,
`runtime-engine`, `rag-store`, `cognitive-engine` dan `persona-engine`.

Build utama repositori menggunakan Memoria dan Consilium serta tidak menambahkan
target aplikasi lama. Direktori `apps/agent-app` dan `modules/persona-engine`
di root tersedia untuk pengembangan generasi berikutnya.

`legacy/CMakeLists.txt` adalah proyek llamaseed terdahulu. File tersebut tidak
membangun agent-app secara otomatis. Cache CMake lama dapat menyimpan path
sebelum pemindahan. Gunakan direktori build baru saat mengompilasi arsip.

Data runtime generasi pertama dipindahkan utuh ke `data/lam/memory/` di bawah
folder legacy. Berkas SQLite, journal dan indeks lama hanya untuk arsip lokal.
Jangan membuka direktori aktif dengan executable generasi pertama.
