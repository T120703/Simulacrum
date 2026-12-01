# Panduan Lengkap Penggunaan `chat-interface` untuk Developer

Dokumen ini ditujukan bagi developer yang ingin mengintegrasikan modul `chat-interface` sebagai dependency di aplikasi mereka. Dokumen mencakup setup CMake, konsep arsitektur, seluruh API publik, pola penggunaan umum, hingga best practices dan troubleshooting.

---

## Daftar Isi

1. [Setup & Integrasi CMake](#1-setup--integrasi-cmake)
2. [Arsitektur & Konsep Kunci](#2-arsitektur--konsep-kunci)
3. [Lifecycle & Thread Safety](#3-lifecycle--thread-safety)
4. [API ChatCLI (Facade Utama)](#4-api-chatcli-facade-utama)
5. [API Widget (ChatWidget, InputWidget, StatsWidget)](#5-api-widget-chatwidget-inputwidget-statswidget)
6. [API Layout (LayoutNode, VBox, HBox, Leaf)](#6-api-layout-layoutnode-vbox-hbox-leaf)
7. [GenerationController & Streaming](#7-generationcontroller--streaming)
8. [Text Utilities (UTF-8 & ANSI)](#8-text-utilities-utf-8--ansi)
9. [Stats Formatter](#9-stats-formatter)
10. [Pola Umum & Best Practices](#10-pola-umum--best-practices)
11. [Troubleshooting](#11-troubleshooting)

---

## 1. Setup & Integrasi CMake

### 1.1 Menambahkan sebagai Dependency

`chat-interface` diekspor sebagai target CMake `Simulacrum::ChatInterface` (alias dari library `chat-interface`). Ada dua cara integrasi:

**Opsi A — Submodule di proyek monorepo (disarankan):**

```cmake
# Di CMakeLists.txt root proyek Anda
add_subdirectory(modules/chat-interface)
```

**Opsi B — Standalone build:**

```bash
cd modules/chat-interface
cmake -S . -B build
cmake --build build -j
```

### 1.2 Menghubungkan ke Target Aplikasi Anda

```cmake
add_executable(my_app src/main.cpp)

target_link_libraries(my_app PRIVATE
    Simulacrum::ChatInterface    # chat-interface
)

target_compile_features(my_app PRIVATE cxx_std_17)
```

**Catatan:** Modul ini **wajib** menggunakan ncurses dengan dukungan wide-character (`ncursesw`). CMake akan otomatis mencari library ini via `find_package(Curses REQUIRED)` dengan `CURSES_NEED_WIDE=TRUE`.

### 1.3 Header yang Perlu Di-include

Hanya header di `include/chat-interface/` yang merupakan **API publik stabil**.

```cpp
// Facade utama (TUI lengkap)
#include "chat-interface/chat_cli.hpp"

// Widget modular (untuk custom layout)
#include "chat-interface/widgets/chat_widget.hpp"
#include "chat-interface/widgets/input_widget.hpp"
#include "chat-interface/widgets/stats_widget.hpp"
#include "chat-interface/widgets/widget.hpp"

// Layout system
#include "chat-interface/layout_node.hpp"
#include "chat-interface/layout_presets.hpp"
#include "chat-interface/region_spec.hpp"

// Utilities
#include "chat-interface/text_utils.hpp"
#include "chat-interface/stats_formatter.hpp"

// State & Controller
#include "chat-interface/chat_state.hpp"
#include "chat-interface/generation_controller.hpp"

// Lifecycle
#include "chat-interface/ncurses_guard.hpp"
#include "chat-interface/window_manager.hpp"
```

### 1.4 Dependensi

`chat-interface` bergantung pada:
- **ncursesw** (wajib, untuk TUI wide-character)
- **C++17** standar (tidak ada dependensi library eksternal lain)

---

## 2. Arsitektur & Konsep Kunci

### 2.1 Namespace

```cpp
namespace simulacrum::ui {
    class ChatCLI;                 // Facade utama TUI
    class WindowManager;           // Sinkronisasi layout ↔ ncurses
    class LayoutNode;              // Base class layout
    class VBox;                    // Container vertikal
    class HBox;                    // Container horizontal
    class Leaf;                    // Terminal node (window)
    class Widget;                  // Base class widget
    class ChatWidget;              // Panel chat (scrollable)
    class InputWidget;             // Panel input (editable)
    class StatsWidget;             // Panel stats (multi-slot)
    class GenerationController;    // Threading & streaming
    class NcursesGuard;            // RAII lifecycle ncurses
    class StatsFormatter;          // Format metrik inferensi
    struct ChatState;              // State bersama antar komponen
    struct InferenceStats;         // Metrik performa inferensi
    struct AppInfo;                // Metadata aplikasi
}
```

### 2.2 Diagram Arsitektur

```text
┌──────────────────────────────────────────────────────────────────────┐
│                    ChatCLI (Facade TUI Utama)                        │
│   • Orkestrasi lifecycle ncurses + widgets + controller              │
│   • Input loop (blocking read + polling saat generate)               │
│   • Slash command handler                                            │
│   • Streaming update & resize handling                               │
└──────────────────────────────────────────────────────────────────────┘
         │                 │                    │                 │
         ▼                 ▼                    ▼                 ▼
┌─────────────────┐ ┌────────────────┐ ┌────────────────┐ ┌──────────────────┐
│ NcursesGuard    │ │ WindowManager  │ │ ChatWidget     │ │ InputWidget      │
│ (RAII ncurses)  │ │ (layout sync)  │ │ (chat pad)     │ │ (editable line)  │
└─────────────────┘ └────────────────┘ └────────────────┘ └──────────────────┘
         │                 │                    │                 │
         ▼                 ▼                    ▼                 ▼
┌─────────────────┐ ┌────────────────┐ ┌────────────────┐ ┌──────────────────┐
│ StatsWidget     │ │ LayoutNode     │ │ Generation     │ │ TextUtils        │
│ (multi-slot)    │ │ (VBox/HBox)    │ │ Controller     │ │ (UTF-8/ANSI)     │
└─────────────────┘ └────────────────┘ └────────────────┘ └──────────────────┘
```

### 2.3 Prinsip Desain

1. **Modular Widget System** — Setiap panel (chat, input, stats) adalah widget independen yang bisa di-mount/unmount/resize secara dinamis.
2. **Layout Tree 2-Pass** — Sistem layout menggunakan algoritma 2-pass (measure → arrange) mirip Flexbox, mendukung fixed/ratio/flex sizing.
3. **Thread-Safe Streaming** — `GenerationController` menjalankan inferensi di thread terpisah, berkomunikasi via `ChatState` dengan atomic flags & mutex.
4. **UTF-8 Aware** — Seluruh operasi teks (wrap, truncate, cursor navigation) aman untuk karakter multibyte (emoji, CJK, dll).
5. **Responsive Resize** — TUI otomatis menyesuaikan layout saat terminal di-resize, tanpa kehilangan state chat.
6. **Non-Blocking Input** — Saat generasi berlangsung, input tetap responsif untuk scroll, cancel, dan resize.

---

## 3. Lifecycle & Thread Safety

### 3.1 Pola Inisialisasi Standar

```cpp
#include "chat-interface/chat_cli.hpp"
using namespace simulacrum::ui;

int main() {
    // 1. Siapkan AppInfo
    AppInfo info;
    info.title      = "My Chat App";
    info.model_info = "Model: Qwen3-0.6B";

    // 2. Definisikan InputProcessor (callback inferensi)
    InputProcessor processor = [](const std::string& input,
                                  InferenceStats& stats,
                                  const GenerationCallbacks& cb) -> std::string {
        // Panggil runtime-engine di sini
        // cb.on_token("Halo ");  // streaming token
        // cb.on_reasoning("..."); // streaming reasoning
        // cb.on_prompt_ready(128); // prompt tokens
        // cb.on_log("Loading..."); // log message
        stats.gen_tokens = 10;
        stats.gen_tps    = 25.5;
        return "Halo dunia!"; // response final
    };

    // 3. Definisikan CommandHandler (opsional, untuk slash commands)
    CommandHandler cmd_handler = [](const std::string& cmd) -> bool {
        if (cmd == "/mycommand") {
            // handle custom command
            return true; // true = sudah ditangani
        }
        return false; // false = biarkan ChatCLI handle (/help, /clear, /quit)
    };

    // 4. Buat & jalankan ChatCLI
    ChatCLI cli(info, std::move(processor), std::move(cmd_handler));
    cli.run(); // blocking loop

    return 0;
}
```

### 3.2 Thread Safety

- **`ChatCLI`** tidak thread-safe — hanya boleh diakses dari thread utama (UI thread).
- **`ChatState`** thread-safe — menggunakan `std::atomic` dan `std::mutex` untuk komunikasi antar thread.
- **`GenerationController`** thread-safe — menjalankan `InputProcessor` di thread terpisah, berkomunikasi via `ChatState`.
- **Widget** tidak thread-safe — hanya boleh diakses dari thread yang memanggil `ChatCLI::run()`.

### 3.3 Shutdown Aman

```cpp
cli.request_quit(); // set flag quit_requested_
// atau
cli.~ChatCLI();     // destructor otomatis cancel & wait
```

Saat `ChatCLI` dihancurkan:
1. `GenerationController::cancel()` dipanggil (set `abort_signal`).
2. `GenerationController::wait_if_running()` menunggu thread inferensi selesai.
3. `NcursesGuard` destructor memanggil `endwin()` untuk restore terminal.

---

## 4. API ChatCLI (Facade Utama)

### 4.1 Constructor

```cpp
ChatCLI(const AppInfo& info, 
        InputProcessor processor,
        CommandHandler cmd_handler = nullptr);
```

**Parameter:**
- `info` — Metadata aplikasi (title, model_info).
- `processor` — Callback inferensi (dipanggil di thread terpisah).
- `cmd_handler` — Callback custom slash command (opsional).

### 4.2 Metode Utama

```cpp
// Jalankan TUI loop (blocking)
void run(const std::string& auto_prompt = "");

// Konfigurasi
void set_strip_thinking(bool v);       // Toggle tampilan <think>
void set_context_size(int size);       // Set context size untuk metrik

// Kontrol
void request_quit();                   // Request quit (non-blocking)

// Akses widget (untuk custom rendering)
std::shared_ptr<StatsWidget> stats_widget() const;
std::shared_ptr<ChatWidget>  chat_widget()  const;
std::shared_ptr<InputWidget> input_widget() const;

// Manipulasi pesan
void add_pending_context(const std::string& role, const std::string& content);
void set_pending_rag_context(const std::string& ctx);
void add_message(const std::string& role, const std::string& content);
void set_last_stats(const InferenceStats& stats);
void show_error(const std::string& message);
void add_system_log(const std::string& log_line);
void add_system_logs(const std::vector<std::string>& logs);
void clear_messages();
```

### 4.3 Contoh Penggunaan Lengkap

```cpp
#include "chat-interface/chat_cli.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum::ui;
using namespace llamaseed::engine;

int main() {
    Runtime runtime;
    runtime.configure_engine("config/runtime.json");

    AppInfo info;
    info.title      = "LAM v2 Agent";
    info.model_info = "Model: Qwen3-0.6B";

    InputProcessor processor = [&](const std::string& input,
                                   InferenceStats& stats,
                                   const GenerationCallbacks& cb) -> std::string {
        GenerationRequest req;
        req.prompt       = input;
        req.max_tokens   = 512;
        req.on_token     = cb.on_token;
        req.on_reasoning = cb.on_reasoning;
        req.on_prompt_ready = cb.on_prompt_ready;
        req.abort_signal = cb.abort_signal;

        auto result = runtime.generate("config/llm.json", req, 
                                       /*stream=*/true, 
                                       /*collect_metrics=*/true);
        if (!result.ok()) {
            cb.on_log("Error: " + result.error_message);
            return "";
        }

        const auto& m = result.value.metrics;
        stats.prompt_tokens  = m.prompt_tokens;
        stats.gen_tokens     = m.gen_tokens;
        stats.gen_tps        = m.generation_tps;
        stats.total_time_ms  = m.total_time_ms;
        stats.context_size   = m.context_size;
        stats.context_usage_percent = m.context_usage_percent;

        return result.value.text;
    };

    CommandHandler cmd_handler = [&](const std::string& cmd) -> bool {
        if (cmd == "/info") {
            // custom command
            return true;
        }
        return false;
    };

    ChatCLI cli(info, std::move(processor), std::move(cmd_handler));
    cli.set_strip_thinking(true);
    cli.set_context_size(8192);
    cli.run();

    runtime.shutdown();
    return 0;
}
```

### 4.4 Slash Commands Bawaan

| Command | Deskripsi |
|---------|-----------|
| `/help` | Tampilkan bantuan |
| `/clear` | Bersihkan riwayat chat |
| `/quit` atau `/exit` | Keluar aplikasi |

Custom command bisa ditambahkan via `CommandHandler`.

---

## 5. API Widget (ChatWidget, InputWidget, StatsWidget)

### 5.1 ChatWidget

Panel chat scrollable dengan dukungan streaming.

```cpp
class ChatWidget : public Widget {
public:
    explicit ChatWidget(std::string name = "chat");

    // Tambah pesan
    void add_message(const std::string& role,
                     const std::string& content,
                     int color_pair = 0,
                     int attr = 0,
                     bool streaming = false);

    // Sisipkan pesan sebelum pesan terakhir (untuk context blocks)
    void insert_message_before_last(const std::string& role,
                                    const std::string& content,
                                    int color_pair = color::SYSTEM,
                                    int attr = A_DIM);

    // Streaming
    bool append_to_last(const std::string& text);
    bool append_reasoning_to_last(const std::string& text);
    bool set_last_streaming_body(const std::string& content, 
                                 const std::string& reasoning);
    void finalize_streaming();
    bool cancel_streaming();
    bool has_streaming() const;

    // Scroll
    void scroll_up(int lines);
    void scroll_down(int lines);
    void scroll_to_top();
    void scroll_to_bottom();

    // Konfigurasi
    void set_show_thinking(bool show);
    bool show_thinking() const;

    // Query
    size_t message_count() const;
    const std::vector<ChatWidgetMessage>& messages() const;

    // Clear
    void clear();
};
```

**Contoh Penggunaan:**

```cpp
auto chat = cli.chat_widget();

// Tambah pesan user
chat->add_message("user", "Halo!", color::USER, A_BOLD);

// Tambah pesan assistant (streaming)
chat->add_message("assistant", "", color::ASSISTANT, 0, /*streaming=*/true);

// Append token streaming
chat->append_to_last("Halo ");
chat->append_to_last("dunia!");

// Finalize streaming
chat->finalize_streaming();

// Sisipkan context block sebelum jawaban assistant
chat->insert_message_before_last("memory", "[MEMORI AKTIF]\n- ...", 
                                 color::SYSTEM, A_DIM);
```

### 5.2 InputWidget

Panel input editable dengan dukungan UTF-8 dan horizontal scroll.

```cpp
class InputWidget : public Widget {
public:
    explicit InputWidget(std::string name = "input");

    // State
    void set_state(InputState state);
    InputState input_state() const;

    // Buffer
    void set_buffer(const std::string& text);
    const std::string& get_buffer() const;
    void clear_buffer();
    void set_cursor_pos(size_t pos);
    size_t cursor_pos() const;

    // Hint
    void set_hint(const std::string& hint);

    // Callbacks
    void set_key_callback(KeyCallback cb);
    void set_submit_callback(SubmitCallback cb);
    void set_change_callback(ChangeCallback cb);
    void set_resize_callback(std::function<void()> cb);

    // Non-blocking poll (untuk scroll/cancel saat generate)
    bool poll_key(int& ret_out, wint_t& ch_out);

    // Blocking read
    InputReadResult read();
};
```

**InputState:**
- `Idle` — Normal input mode
- `Generating` — Saat generasi berlangsung (input disabled, tampilkan status)
- `Command` — Saat user mengetik slash command
- `Disabled` — Input dinonaktifkan

**Contoh Penggunaan:**

```cpp
auto input = cli.input_widget();

// Set hint
input->set_hint("Ketik pesan atau /help...");

// Set callback submit
input->set_submit_callback([](const std::string& text) {
    std::cout << "User submitted: " << text << "\n";
});

// Set callback change (untuk deteksi slash command)
input->set_change_callback([](const std::string& buffer) {
    if (!buffer.empty() && buffer[0] == '/') {
        // switch to command mode
    }
});
```

### 5.3 StatsWidget

Panel stats multi-slot dengan dukungan streaming slot.

```cpp
class StatsWidget : public Widget {
public:
    explicit StatsWidget(std::string name = "stats");

    // Set slot statis
    void set_slot(const std::string& id,
                  const std::string& content,
                  int color_pair = 0,
                  int attr = 0,
                  int order = -1);

    // Update slot
    void update_slot(const std::string& id, const std::string& content);

    // Set slot streaming (dipanggil ulang tiap frame)
    void set_streaming_slot(const std::string& id,
                            std::function<std::string()> fn,
                            int color_pair = 0,
                            int attr = 0,
                            int order = -1);

    // Remove/hide/show slot
    void remove_slot(const std::string& id);
    void hide_slot(const std::string& id);
    void show_slot(const std::string& id);

    // Query
    size_t slot_count() const;
    bool has_slot(const std::string& id) const;

    // Clear
    void clear();
};
```

**Contoh Penggunaan:**

```cpp
auto stats = cli.stats_widget();

// Set slot statis
stats->set_slot("model", "Model: Qwen3-0.6B", color::USER, A_BOLD, /*order=*/1);
stats->set_slot("log", "Loading...", color::SYSTEM, A_DIM, /*order=*/0);

// Set slot streaming (update otomatis tiap frame)
stats->set_streaming_slot("metrics", []() {
    return "ctx: 42% | decode: 45.6 t/s | gen: 18.2 t/s";
}, color::SYSTEM, A_DIM, /*order=*/2);

// Update slot
stats->update_slot("log", "Ready");

// Hide slot
stats->hide_slot("log");
```

---

## 6. API Layout (LayoutNode, VBox, HBox, Leaf)

### 6.1 LayoutNode

Base class untuk semua node layout.

```cpp
class LayoutNode {
public:
    using Ptr = std::shared_ptr<LayoutNode>;

    // Layout computation (2-pass)
    void layout(const WindowRect& available);

    // Query
    const WindowRect& rect() const;
    const std::string& name() const;
    LayoutNode* find(const std::string& name);
    std::vector<LayoutNode*> leaves();

    // Configuration
    void set_name(const std::string& n);
    void set_spec(const RegionSpec& s);
    void set_padding(int p);
    void set_margin(int m);
};
```

### 6.2 RegionSpec

Spesifikasi sizing untuk layout node.

```cpp
struct RegionSpec {
    enum class Sizing { Fixed, Ratio, Flex };

    Sizing sizing;
    int    fixed_size;
    float  ratio_;
    float  flex_weight;
    int    min_size;
    int    max_size;

    // Factory helpers
    static RegionSpec fixed(int size, int min_s = 0, int max_s = 0);
    static RegionSpec ratio(float r, int min_s = 0, int max_s = 0);
    static RegionSpec flex(float weight = 1.0f, int min_s = 0, int max_s = 0);

    // Resolve ke ukuran absolut
    int resolve(int available) const;
    int apply_constraints(int value) const;
};
```

**Contoh Penggunaan:**

```cpp
// Fixed size: 3 baris
auto stats = RegionSpec::fixed(3, /*min=*/1, /*max=*/10);

// Ratio: 25% dari available
auto sidebar = RegionSpec::ratio(0.25f);

// Flex: ambil sisa ruang dengan weight 1.0
auto chat = RegionSpec::flex(1.0f, /*min=*/3);
```

### 6.3 VBox & HBox

Container untuk layout vertikal/horizontal.

```cpp
class VBox : public Container {
public:
    int spacing() const;
    void set_spacing(int s);
};

class HBox : public Container {
public:
    int spacing() const;
    void set_spacing(int s);
};
```

**Contoh Penggunaan:**

```cpp
// Layout vertikal: chat (flex) + stats (fixed 3) + input (fixed 1)
auto root = make_vbox();
root->set_name("root");
root->add_leaf("chat",  RegionSpec::flex(1.0f, /*min=*/3));
root->add_leaf("stats", RegionSpec::fixed(3, /*min=*/1, /*max=*/10));
root->add_leaf("input", RegionSpec::fixed(1, /*min=*/1, /*max=*/2));

// Layout horizontal: sidebar (25%) + main (75%)
auto hbox = make_hbox();
hbox->add_leaf("sidebar", RegionSpec::ratio(0.25f));
hbox->add_leaf("main",    RegionSpec::flex(1.0f));
```

### 6.4 Leaf

Terminal node (representasi window).

```cpp
class Leaf : public LayoutNode {
public:
    explicit Leaf(std::string name = "", 
                  RegionSpec spec = RegionSpec::fixed(1));
};
```

**Factory Helper:**

```cpp
inline std::shared_ptr<Leaf> make_leaf(const std::string& name,
                                       RegionSpec spec = RegionSpec::fixed(1));
```

### 6.5 Layout Presets

Preset layout bawaan.

```cpp
namespace simulacrum::ui::presets {
    // Layout klasik: chat + stats + input
    inline std::shared_ptr<LayoutNode> classic_chat(int stats_height = layout::STATS_HEIGHT);
}
```

**Contoh Penggunaan:**

```cpp
auto root = presets::classic_chat(/*stats_height=*/3);
```

---

## 7. GenerationController & Streaming

### 7.1 GenerationController

Mengelola threading & streaming untuk inferensi.

```cpp
class GenerationController {
public:
    GenerationController(ChatState& state, InputProcessor processor);
    ~GenerationController();

    // Start generation (non-blocking, spawn thread)
    void start(const std::string& input);

    // Cancel generation (set abort_signal)
    void cancel();

    // Finish generation (wait thread & cleanup)
    void finish();

    // Query
    bool is_running() const;
    void wait_if_running();
};
```

### 7.2 GenerationCallbacks

Callback untuk streaming & logging.

```cpp
struct GenerationCallbacks {
    std::function<void(const std::string& piece)> on_token;
    std::function<void(const std::string& piece)> on_reasoning;
    std::function<void(size_t prompt_tokens)>     on_prompt_ready;
    std::function<void(const std::string& log)>   on_log;
    std::shared_ptr<std::atomic<bool>>            abort_signal;
};
```

### 7.3 InputProcessor

Signature callback inferensi.

```cpp
using InputProcessor = std::function<std::string(
    const std::string& input,
    InferenceStats& stats,
    const GenerationCallbacks& callbacks)>;
```

**Contoh Penggunaan:**

```cpp
InputProcessor processor = [](const std::string& input,
                              InferenceStats& stats,
                              const GenerationCallbacks& cb) -> std::string {
    // Streaming token
    cb.on_token("Halo ");
    cb.on_token("dunia!");

    // Streaming reasoning
    cb.on_reasoning("Berpikir...");

    // Prompt ready
    cb.on_prompt_ready(128);

    // Log
    cb.on_log("Generating...");

    // Check abort
    if (cb.abort_signal && cb.abort_signal->load()) {
        return ""; // cancelled
    }

    // Update stats
    stats.gen_tokens = 2;
    stats.gen_tps    = 25.5;

    return "Halo dunia!";
};
```

### 7.4 ChatState

State bersama antar komponen (thread-safe).

```cpp
struct ChatState {
    std::vector<ChatMessage> messages;
    std::string              error_message;
    InferenceStats           last_stats;
    bool                     has_stats = false;

    // Atomic flags
    std::atomic<bool> is_generating{false};
    std::atomic<bool> generation_done{false};
    std::atomic<bool> cancel_requested{false};

    // Streaming state (protected by mutex)
    std::mutex          streaming_mtx;
    std::string         streaming_content;
    std::string         streaming_reasoning;
    std::atomic<bool>   streaming_dirty{false};
    std::atomic<bool>   streaming_active{false};
    std::atomic<size_t> streaming_gen_tokens{0};
    std::atomic<size_t> streaming_prompt_tokens{0};

    // Configuration
    bool strip_thinking = true;

    // Log queue (protected by mutex)
    std::mutex               log_mtx;
    std::vector<std::string> pending_log_queue;
    std::atomic<bool>        log_dirty{false};

    // Pending state (untuk komunikasi antar thread)
    std::string              pending_response;
    std::string              pending_reasoning;
    std::vector<ChatMessage> pending_context_blocks;
    InferenceStats           pending_stats;
    std::string              pending_error;
};
```

---

## 8. Text Utilities (UTF-8 & ANSI)

### 8.1 ANSI Strip

```cpp
namespace simulacrum::ui::text {
    // Strip semua ANSI escape sequences dari string
    std::string strip_ansi(const std::string& s);
}
```

**Contoh Penggunaan:**

```cpp
std::string colored = "\x1b[31mHalo\x1b[0m dunia";
std::string plain   = text::strip_ansi(colored); // "Halo dunia"
```

### 8.2 UTF-8 Navigation

```cpp
namespace simulacrum::ui::text {
    // Konversi wint_t ke UTF-8 string
    std::string wint_to_utf8(wint_t wc);

    // Navigasi batas karakter UTF-8 (aman untuk multi-byte)
    size_t utf8_prev_char_pos(const std::string& s, size_t byte_pos);
    size_t utf8_next_char_pos(const std::string& s, size_t byte_pos);

    // Hapus 1 karakter UTF-8 terakhir dari string
    void pop_last_utf8_char(std::string& s);
}
```

**Contoh Penggunaan:**

```cpp
std::string s = "Aé🚀";

// Navigasi mundur
size_t pos = s.size();
pos = text::utf8_prev_char_pos(s, pos); // pos = 5 (setelah 🚀)
pos = text::utf8_prev_char_pos(s, pos); // pos = 2 (setelah é)

// Hapus karakter terakhir
text::pop_last_utf8_char(s); // s = "Aé"
```

### 8.3 UTF-8 Display Width

```cpp
namespace simulacrum::ui::text {
    // Estimasi jumlah kolom tampilan UTF-8 (independen locale)
    int utf8_display_width(const std::string& s);

    // Potong string UTF-8 agar lebar tampilannya <= max_width 
    // tanpa membelah codepoint
    std::string utf8_truncate_to_width(const std::string& s, int max_width);
}
```

**Contoh Penggunaan:**

```cpp
std::string s = "Aé🚀";
int width = text::utf8_display_width(s); // 4 (A=1, é=1, 🚀=2)

std::string truncated = text::utf8_truncate_to_width(s, 2); // "Aé"
```

### 8.4 Word Wrap

```cpp
namespace simulacrum::ui::text {
    // Word-wrap text ke lebar kolom tertentu 
    // (menjaga '\n', aman UTF-8)
    std::vector<std::string> wrap_text(const std::string& text, int width);
}
```

**Contoh Penggunaan:**

```cpp
std::string text = "satu dua\ntiga empat lima";
auto lines = text::wrap_text(text, 8);
// lines = {"satu dua", "tiga", "empat", "lima"}
```

---

## 9. Stats Formatter

### 9.1 InferenceStats

Struktur metrik performa inferensi.

```cpp
struct InferenceStats {
    size_t prompt_tokens  = 0;
    double decode_time_ms = 0.0;
    double decode_tps     = 0.0;
    bool   cache_hit      = false;
    size_t reused_tokens  = 0;
    double reuse_time_ms  = 0.0;
    double reuse_tps      = 0.0;
    size_t gen_tokens     = 0;
    double gen_time_ms    = 0.0;
    double gen_tps        = 0.0;
    double total_time_ms  = 0.0;
    size_t context_size          = 2048;
    double context_usage_percent = 0.0;
};
```

### 9.2 StatsFormatter

```cpp
class StatsFormatter {
public:
    // Format footer box (multi-line)
    static std::string format_footer(const InferenceStats& stats);

    // Format compact (single-line)
    static std::string format_compact(const InferenceStats& stats);

    // Format status line (untuk StatsWidget)
    static std::string format_status_line(const InferenceStats& stats);
};
```

**Contoh Penggunaan:**

```cpp
InferenceStats stats;
stats.prompt_tokens = 128;
stats.decode_tps    = 45.6;
stats.gen_tokens    = 64;
stats.gen_tps       = 18.2;
stats.cache_hit     = true;
stats.reused_tokens = 32;
stats.reuse_tps     = 120.5;
stats.total_time_ms = 3456.78;
stats.context_usage_percent = 42.0;

// Status line (untuk StatsWidget)
std::string status = StatsFormatter::format_status_line(stats);
// "ctx: 42% | decode: 45.6 t/s | gen: 18.2 t/s | reuse: 32 tok"

// Footer box (untuk display di chat)
std::string footer = StatsFormatter::format_footer(stats);
// ╭────────────────────────────────────────────────╮
// │ decode: 45.6 t/s (128 tok)                     │
// │ gen   : 18.2 t/s (64 tok)                      │
// ├────────────────────────────────────────────────┤
// │ reuse: 32 tok @ 120.5 t/s                      │
// │ total: 3.46 detik                              │
// ╰────────────────────────────────────────────────╯
```

---

## 10. Pola Umum & Best Practices

### 10.1 Integrasi dengan runtime-engine

```cpp
#include "chat-interface/chat_cli.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum::ui;
using namespace llamaseed::engine;

class ChatApp {
    Runtime runtime_;
    std::unique_ptr<ChatCLI> cli_;

public:
    void initialize() {
        runtime_.configure_engine("config/runtime.json");

        AppInfo info;
        info.title      = "LAM v2 Agent";
        info.model_info = "Model: Qwen3-0.6B";

        InputProcessor processor = [this](const std::string& input,
                                          InferenceStats& stats,
                                          const GenerationCallbacks& cb) {
            return this->process_input(input, stats, cb);
        };

        CommandHandler cmd_handler = [this](const std::string& cmd) {
            return this->handle_command(cmd);
        };

        cli_ = std::make_unique<ChatCLI>(info, std::move(processor), 
                                         std::move(cmd_handler));
        cli_->set_strip_thinking(true);
        cli_->set_context_size(8192);
    }

    std::string process_input(const std::string& input,
                              InferenceStats& stats,
                              const GenerationCallbacks& cb) {
        GenerationRequest req;
        req.prompt          = input;
        req.max_tokens      = 512;
        req.on_token        = cb.on_token;
        req.on_reasoning    = cb.on_reasoning;
        req.on_prompt_ready = cb.on_prompt_ready;
        req.abort_signal    = cb.abort_signal;

        auto result = runtime_.generate("config/llm.json", req, 
                                        /*stream=*/true, 
                                        /*collect_metrics=*/true);
        if (!result.ok()) {
            cb.on_log("Error: " + result.error_message);
            return "";
        }

        const auto& m = result.value.metrics;
        stats.prompt_tokens         = m.prompt_tokens;
        stats.decode_time_ms        = m.prompt_time_ms;
        stats.decode_tps            = m.prefill_tps;
        stats.cache_hit             = m.cache_hit;
        stats.reused_tokens         = m.reused_tokens;
        stats.reuse_time_ms         = m.reuse_time_ms;
        stats.reuse_tps             = m.reuse_tps;
        stats.gen_tokens            = m.gen_tokens;
        stats.gen_time_ms           = m.gen_time_ms;
        stats.gen_tps               = m.generation_tps;
        stats.total_time_ms         = m.total_time_ms;
        stats.context_size          = m.context_size;
        stats.context_usage_percent = m.context_usage_percent;

        return result.value.text;
    }

    bool handle_command(const std::string& cmd) {
        if (cmd == "/info") {
            cli_->add_message("system", "Model: Qwen3-0.6B\nContext: 8192");
            return true;
        }
        return false;
    }

    void run() {
        cli_->run();
    }

    void shutdown() {
        runtime_.shutdown();
    }
};

int main() {
    ChatApp app;
    app.initialize();
    app.run();
    app.shutdown();
    return 0;
}
```

### 10.2 Custom Layout

```cpp
#include "chat-interface/window_manager.hpp"
#include "chat-interface/layout_presets.hpp"

using namespace simulacrum::ui;

void setup_custom_layout(WindowManager& wm) {
    // Layout: sidebar (20%) + main (80%)
    auto root = make_hbox();
    root->set_name("root");

    // Sidebar
    auto sidebar = make_vbox();
    sidebar->set_name("sidebar");
    sidebar->add_leaf("menu", RegionSpec::flex(1.0f));
    sidebar->add_leaf("status", RegionSpec::fixed(3));

    // Main area
    auto main = make_vbox();
    main->set_name("main");
    main->add_leaf("chat", RegionSpec::flex(1.0f, /*min=*/3));
    main->add_leaf("stats", RegionSpec::fixed(3));
    main->add_leaf("input", RegionSpec::fixed(1));

    root->add(sidebar);
    root->add(main);

    // Set spacing
    root->set_spacing(1);
    sidebar->set_spacing(1);
    main->set_spacing(1);

    wm.set_layout(root);
}
```

### 10.3 Streaming dengan Context Blocks

```cpp
// Sisipkan context block (RAG/memory) sebelum jawaban assistant
cli.set_pending_rag_context("[MEMORI AKTIF]\n- Keputusan: Pakai H-CSR\n- Preferensi: Bahasa Indonesia");

// Atau custom context block
cli.add_pending_context("tool", "[TOOL RESULT]\n- Search: 5 hasil ditemukan");

// Context block akan otomatis disisipkan sebelum jawaban assistant
// saat streaming dimulai
```

### 10.4 Error Handling

```cpp
InputProcessor processor = [](const std::string& input,
                              InferenceStats& stats,
                              const GenerationCallbacks& cb) -> std::string {
    try {
        // inferensi
        return result;
    } catch (const std::bad_alloc&) {
        cb.on_log("Error: Kehabisan memori");
        return ""; // ChatCLI akan tampilkan error di chat
    } catch (const std::exception& e) {
        cb.on_log("Error: " + std::string(e.what()));
        return "";
    }
};
```

### 10.5 Auto-Prompt (Non-Interactive Mode)

```cpp
// Jalankan dengan auto-prompt (untuk testing/scripting)
cli.run("Halo, apa kabar?");
// ChatCLI akan otomatis submit prompt ini dan keluar setelah selesai
```

---

## 11. Troubleshooting

### 11.1 ncurses Tidak Ditemukan

**Gejala:** CMake error `find_package(Curses REQUIRED)` gagal.

**Penyebab:** Library ncursesw tidak terinstall.

**Solusi:**
```bash
# Ubuntu/Debian
sudo apt-get install libncursesw5-dev

# Fedora
sudo dnf install ncurses-devel

# Arch
sudo pacman -S ncurses

# macOS (via Homebrew)
brew install ncurses
```

### 11.2 Terminal Tidak Support UTF-8

**Gejala:** Emoji atau karakter CJK tampil sebagai kotak kosong atau terpotong.

**Penyebab:** Terminal tidak di-set ke UTF-8 locale.

**Solusi:**
```bash
# Cek locale
locale

# Set UTF-8 locale
export LC_ALL=en_US.UTF-8
export LANG=en_US.UTF-8
```

### 11.3 Crash saat Resize Terminal

**Gejala:** Aplikasi crash saat terminal di-resize.

**Penyebab:** Widget tidak di-remount setelah resize.

**Solusi:** Pastikan `WindowManager::handle_resize()` dipanggil saat menerima `KEY_RESIZE`:

```cpp
// Di ChatCLI::process_input()
while (input_widget_->poll_key(ret, ch)) {
    if (is_key_code && ikey == KEY_RESIZE) {
        on_resize(); // ini sudah otomatis di-handle
    }
}
```

### 11.4 Streaming Token Tidak Muncul

**Gejala:** Token tidak muncul di chat saat streaming.

**Penyebab:** `cb.on_token` tidak dipanggil atau `ChatWidget::append_to_last()` gagal.

**Solusi:**
1. Pastikan `cb.on_token` di-set di `GenerationRequest`:
```cpp
req.on_token = cb.on_token;
```
2. Pastikan ada pesan streaming aktif:
```cpp
chat_widget->add_message("assistant", "", color::ASSISTANT, 0, /*streaming=*/true);
```

### 11.5 Cancel Generation Tidak Berfungsi

**Gejala:** Tekan Ctrl-C/ESC tapi generasi tidak berhenti.

**Penyebab:** `abort_signal` tidak di-check di loop inferensi.

**Solusi:** Check `abort_signal` secara periodik di loop inferensi:
```cpp
for (int i = 0; i < max_tokens; ++i) {
    if (cb.abort_signal && cb.abort_signal->load()) {
        break; // cancelled
    }
    // ... generate token ...
}
```

### 11.6 Layout Tidak Sesuai Harapan

**Gejala:** Widget tidak tampil dengan ukuran yang diharapkan.

**Penyebab:** `RegionSpec` tidak di-set dengan benar.

**Solusi:**
1. Gunakan `RegionSpec::flex()` untuk widget yang harus mengambil sisa ruang.
2. Gunakan `RegionSpec::fixed()` untuk widget dengan ukuran tetap.
3. Gunakan `RegionSpec::ratio()` untuk widget dengan ukuran proporsional.
4. Set `min_size` dan `max_size` untuk batasan:
```cpp
auto chat = RegionSpec::flex(1.0f, /*min=*/3, /*max=*/100);
```

### 11.7 Warna Tidak Tampil

**Gejala:** Widget tampil tanpa warna meski terminal support.

**Penyebab:** `has_colors()` return false atau `init_pair()` tidak dipanggil.

**Solusi:**
1. Pastikan terminal support warna (`tput colors` > 0).
2. `NcursesGuard` otomatis memanggil `start_color()` dan `init_pair()`.
3. Gunakan `color_pair` yang sudah di-init:
```cpp
chat_widget->add_message("user", "Halo", color::USER, A_BOLD);
```

### 11.8 Memory Leak saat Streaming

**Gejala:** RAM terus bertambah saat streaming panjang.

**Penyebab:** `streaming_content` di `ChatState` tidak di-clear setelah finalize.

**Solusi:** Pastikan `ChatWidget::finalize_stream()` dipanggil setelah streaming selesai:
```cpp
chat_widget->finalize_streaming();
```

### 11.9 Slash Command Tidak Terdeteksi

**Gejala:** Ketik `/help` tapi tidak trigger command handler.

**Penyebab:** `InputWidget::set_change_callback()` tidak di-set.

**Solusi:**
```cpp
input_widget->set_change_callback([this](const std::string& buffer) {
    if (!buffer.empty() && buffer[0] == '/') {
        input_widget->set_state(InputState::Command);
    } else if (input_widget->input_state() == InputState::Command) {
        input_widget->set_state(InputState::Idle);
    }
});
```

### 11.10 Terminal Corrupt setelah Exit

**Gejala:** Terminal tampil aneh setelah aplikasi exit.

**Penyebab:** `NcursesGuard` destructor tidak dipanggil (mis. karena exception).

**Solusi:**
1. Pastikan `ChatCLI` di-destroy dengan benar:
```cpp
{
    ChatCLI cli(info, processor);
    cli.run();
} // destructor otomatis dipanggil di sini
```
2. Atau panggil `endwin()` manual jika perlu:
```cpp
cli.~ChatCLI(); // explicit destructor
```

---

## Ringkasan Cepat

```cpp
#include "chat-interface/chat_cli.hpp"
using namespace simulacrum::ui;

int main() {
    AppInfo info;
    info.title      = "My Chat App";
    info.model_info = "Model: Qwen3-0.6B";

    InputProcessor processor = [](const std::string& input,
                                  InferenceStats& stats,
                                  const GenerationCallbacks& cb) {
        cb.on_token("Halo ");
        cb.on_token("dunia!");
        stats.gen_tokens = 2;
        return "Halo dunia!";
    };

    ChatCLI cli(info, std::move(processor));
    cli.set_strip_thinking(true);
    cli.set_context_size(8192);
    cli.run();

    return 0;
}
```

---

## Referensi Lebih Lanjut

- **`modules/chat-interface/tests/test_main.cpp`** — Unit test lengkap untuk text_utils, layout, stats_formatter, dan generation_controller.
- **`apps/agent-app/src/main.cpp`** — Contoh integrasi penuh dengan LAM v2 Agent.
- **`docs/Desain-Dasar-LAMv2.md`** — Filosofi arsitektur LAM v2 (4 Posisi Konteks).

---

Dokumen ini mencakup seluruh API publik `chat-interface` dari perspektif consumer. Untuk pertanyaan spesifik atau bug, silakan merujuk ke test suite atau dokumentasi arsitektur internal.