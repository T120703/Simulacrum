# ROADMAP: `modules/nexus`

`modules/nexus` (`Simulacrum::Nexus`, namespace `simulacrum::nexus`) adalah simpul **Universal I/O** (zero-rebuild: in-process, out-of-process IPC, dan MCP-compatible) sekaligus **Unified Clock & Temporal Scheduler** untuk ekosistem Simulacrum.

## Prinsip & Invarian Arsitektur

1. **Zero-Rebuild Extensibility**: Penambahan I/O baru (CLI eksternal, GUI, bot, audio daemon, sensor, MCP server) tidak memerlukan kompilasi ulang `agent-app` atau `modules/nexus` — cukup lewat *drop-in manifest* (`config/nexus.d/*.json` dengan hot-reload) atau *live-attach* ke listener lokal.
2. **Monolithic Static Friendly (`LAM_MONOLITHIC=ON`)**: Tidak bergantung pada `dlopen()` / `.so` dan tidak menambah dependensi eksternal berat (hanya C++17 STL, `nlohmann_json`, serta POSIX pipe/socket standar).
3. **Strict Acyclic Dependency DAG**:
   - Level 0: `primitives/clock-core` (`Simulacrum::NexusClock`) — pure C++17 STL, tanpa JSON/socket.
   - Level 1: `primitives/io-protocol` (`Simulacrum::NexusProtocol`) — bergantung pada `clock-core` + `nlohmann_json`.
   - Level 2: `primitives/transport-core` (`Simulacrum::NexusTransport`) — bergantung pada `io-protocol`.
   - Level 3: `primitives/mcp-bridge` (`Simulacrum::NexusMcp`) — bergantung pada `transport-core`.
   - Level 4: `orchestration/nexus-runtime` (`Simulacrum::NexusCore`) — menyatukan seluruh primitives.
   - Facade: `Simulacrum::Nexus` (`include/nexus/*.hpp`).
4. **RAM-Bounded (Target Edge 4GB)**: Antrean in-process dan frame decoder eksternal wajib dibatasi (`max_queue_depth`, `max_frame_bytes`) dengan status backpressure eksplisit.
5. **Deadlock-Free Callbacks**: Callback publik (`ClockCallback`, `EnvelopeHandler`, `RouteHandler`, `EndpointLifecycleCb`) tidak pernah dipanggil saat mutex internal dipegang.
6. **Single Cancellation Primitive**: Pembatalan lintas endpoint (`control/cancel`) terhubung langsung ke `std::shared_ptr<std::atomic<bool>>` (`abort_signal`).

---

## Fase Implementasi

### [x] Phase 0 — Module Skeleton, Docs, & `clock-core`
**Target CMake:** `Simulacrum::NexusClock`

- **Deliverables:**
  - Struktur direktori `modules/nexus/` sesuai konvensi umbrella (`include/nexus/`, `docs/`, `submodules/primitives/`, `submodules/orchestration/`, `tests/`).
  - `modules/nexus/docs/ARCHITECTURE.md` (kontrak wire protocol `nexus/hello`, `clock/update`, framing NDJSON/Content-Length/BinaryMux, dan skema `config/nexus.d/*.json`).
  - `submodules/primitives/clock-core/`:
    - `clock_types.hpp` (`DayPart`, `LocalCalendar`, `ClockStamp`, `ClockEventKind`, `ClockEvent`).
    - `clock.hpp` (`IClock`, `SystemClock`, `ManualClock`).
    - `timer_scheduler.hpp` (`TimerScheduler`: `schedule_after`, `schedule_every`, `schedule_at_wall`, `watch_idle`, `notify_activity`, `watch_daypart_change`, mode `poll_due()` dan background driver event-driven `wait_until`).
  - Unit test `test_clock_core`:
    - Determinisme `ManualClock` (uji cooldown 30 menit & idle 60 detik dalam < 5 ms).
    - Coalescing tick terlewat, cancel timer dari dalam callback (anti-deadlock), `IdleReached` / `ActivityResumed`, transisi `DayPartChanged`, dan start/stop background driver yang bersih.
- **Exit Criteria:** `ctest -R nexus_clock` 100% lulus dengan `-Wall -Wextra -Wpedantic`, tanpa dependensi non-STL.

---

### [ ] Phase 1 — `io-protocol` (Universal Envelope, Capabilities, & Wire Codec)
**Target CMake:** `Simulacrum::NexusProtocol`

- **Deliverables:**
  - `submodules/primitives/io-protocol/`:
    - `status.hpp` (`NexusStatus`, `Result<T>`, `Result<void>`).
    - `envelope.hpp` (`IoEnvelope`, `MessageKind`, `Modality`, `AudioChunk`, `BinaryBlob`, `IoPayload`, `IoError`, `methods::*`).
    - `capabilities.hpp` (`EndpointRole`, `RiskTier`, `ToolDescriptor`, `ResourceDescriptor`, `PromptDescriptor`, `ClockSubscription`, `EndpointCapabilities`, JSON round-trip, wildcard subscription matcher).
    - `wire_codec.hpp` (`encode_jsonrpc` / `decode_jsonrpc`, `encode_wire_frame`, stateful `WireFrameDecoder` untuk `Ndjson`, `ContentLength`, dan `BinaryMux` 16-byte header dengan batas `max_frame_bytes`).
  - Unit test `test_io_protocol`:
    - Round-trip JSON-RPC 2.0 (Request, Response, Notification, Error, StreamChunk, ClockUpdate).
    - Streaming chunk terpecah-pecah (1 byte per `feed()`) pada `Ndjson`, `ContentLength`, dan `BinaryMux` (termasuk `AudioChunk` PCM float32 tanpa base64).
    - Penolakan frame korup dan oversized frame (`> max_frame_bytes`) tanpa kebocoran memori.
- **Exit Criteria:** `ctest -R nexus_protocol` 100% lulus.

---

### [ ] Phase 2 — `transport-core` (In-Process, Stdio, Subprocess, & Unix Socket)
**Target CMake:** `Simulacrum::NexusTransport`

- **Deliverables:**
  - `submodules/primitives/transport-core/`:
    - `transport.hpp` (`ITransport`, `ITransportListener`, konfigurasi & factory functions).
    - `InProcessTransport` (paired host/endpoint, zero-serialization, bounded queue + `BackpressureDropped`, mode inline deterministik & async dispatch).
    - `StdioTransport` (stdin/stdout proses berjalan).
    - `SubprocessStdioTransport` (fork/exec POSIX pipe, env & cwd, stderr callback, graceful `SIGTERM` + fallback `SIGKILL`, proteksi zombie process).
    - `UnixSocketClientTransport` & `UnixSocketListener` (POSIX `AF_UNIX` untuk mode *live-attach* dan IPC lokal, kompatibel `-static`).
    - *(Opsional Phase 2b)* `LocalTcpClientTransport` & `LocalTcpListener` (`127.0.0.1` loopback untuk klien lintas container/emulator).
  - Unit test `test_transport_core`:
    - `InProcessTransport`: concurrency multi-producer, backpressure penuh, clean close.
    - `SubprocessStdioTransport`: spawn proses echo/helper lokal, kirim/terima NDJSON, stderr capture, crash detection, dan clean termination.
    - `UnixSocketListener` + `UnixSocketClientTransport`: multi-client live-attach, kirim JSON & `BinaryMux`, disconnect cleanup.
- **Exit Criteria:** `ctest -R nexus_transport` 100% lulus tanpa thread leak, FD leak, atau zombie process.

---

### [x] Phase 3 — `mcp-bridge` (MCP Client & Server Interoperability)
**Target CMake:** `Simulacrum::NexusMcp`

- **Deliverables:**
  - `submodules/primitives/mcp-bridge/`:
    - `mcp_bridge.hpp` (`McpClientBridge`, `McpServerBridge`).
    - Handshake MCP JSON-RPC 2.0 (`initialize` → `notifications/initialized`).
    - Discovery & eksekusi: `tools/list`, `tools/call`, `resources/list`, `resources/read`, `resources/subscribe`, `prompts/list`, serta notifikasi `notifications/resources/updated` & `notifications/tools/list_changed`.
    - Pemetaan 1:1 ke `EndpointCapabilities` dan `IoEnvelope` milik Nexus.
  - Unit test `test_mcp_bridge`:
    - End-to-end `McpClientBridge` ↔ `McpServerBridge` melalui `InProcessTransport` dan `SubprocessStdioTransport` (mock MCP server).
    - Verifikasi timeout, error JSON-RPC, tool call, resource read/subscribe notification, dan disconnect recovery.
- **Exit Criteria:** `ctest -R nexus_mcp` 100% lulus.

---

### [x] Phase 4 — `nexus-runtime` (`NexusHub`) & Umbrella Facade
**Target CMake:** `Simulacrum::NexusCore`, `Simulacrum::Nexus`

- **Deliverables:**
  - `submodules/orchestration/nexus-runtime/`:
    - `manifest.hpp` (`EndpointManifest`, `NexusHubConfig`, parser `config/nexus.json` & `config/nexus.d/*.json`).
    - `nexus_hub.hpp` (`NexusHub`):
      - Integrasi 1 `IClock` + 1 `TimerScheduler` untuk seluruh endpoint (`ClockSubscription` otomatis didaftarkan saat handshake dan dibersihkan saat detach).
      - `EndpointRegistry` & router berbasis `target_endpoint` dan `event_subscriptions` (wildcard prefix).
      - Dukungan 3 jalur registrasi sekaligus: `attach_in_process`, `attach_manifest` / `reload_manifests()` (hot-reload via clock scan), dan `UnixSocketListener` *live-attach* (dengan dukungan opsional `auth_token`).
      - Auto-restart dengan backoff untuk subprocess adapter yang crash.
      - `PolicyHook` (host security gate + batas `max_risk_tier`).
      - `CancellationRegistry` (`register_cancellable` → `std::shared_ptr<std::atomic<bool>>`).
  - Facade headers `modules/nexus/include/nexus/*.hpp` dan `modules/nexus/CMakeLists.txt`.
  - Registrasi `add_subdirectory(modules/nexus)` di root `CMakeLists.txt`.
  - Smoke & integration test `test_nexus_facade`:
    - Live-attach endpoint baru saat `NexusHub` berjalan tanpa restart.
    - Drop-in file JSON baru ke folder temp `nexus.d/` → auto-discover → kirim `chat/input` → terima `chat/token` & `clock/update` → hapus file JSON → auto-detach.
    - Integrasi MCP server lewat manifest `"protocol": "mcp"` → muncul di `list_all_tools()` dan bisa dipanggil lewat `call_tool()`.
    - Cancellation via `control/cancel` membalik `abort_signal` secara atomik.
- **Exit Criteria:** `ctest -R nexus` 100% lulus, termasuk build penuh dengan `-DLAM_MONOLITHIC=ON`.

---

### [ ] Phase 5 — Integrasi Bertahap ke `apps/agent-app`
**Target:** `agent-core`, `agent-app` (non-breaking)

- **Prasyarat Inspeksi Sebelum Implementasi:**
  - Audit `modules/cognitive-engine/primitives/tool-registry` untuk memverifikasi dukungan `unregister_tool()` (untuk hot-unplug tool dari adapter/MCP yang disconnect).
- **Deliverables:**
  - **Clock Unification**: Suntikkan `IClock::Ptr` dari `NexusHub` ke `ChatAgent` dan migrasi `idle_monitor_loop()` (greeting idle + trigger konsolidasi) ke `NexusHub::scheduler().watch_idle(...)`.
  - **TUI sebagai Endpoint In-Process**: Bungkus `ChatCLI` di `apps/agent-app/src/main.cpp` menjadi `InProcess` endpoint (`tui.chat_cli`) yang berlangganan `chat/token`, `chat/reasoning`, `outbox/*`, `cognitive/context`, dan `clock/update` (250 ms) — menggantikan polling manual `set_idle_tick_handler`.
  - **Dynamic Tool Bridge**: Hubungkan `NexusHub::set_endpoint_lifecycle_callback` ke `CognitiveCore::tools()` dengan menghormati `RiskTier` dan `PolicyHook`.
  - **Headless / Gateway Flags di `agent-app`**: Tambah opsi CLI `--nexus-config <path>` dan `--headless-stdio` agar `agent-app` dapat berjalan tanpa `ncurses` atau bersamaan dengan TUI + Unix Socket listener.
  - Tambah `config/nexus.json` default (disabled/minimal secara aman bila tidak dikonfigurasi).
- **Exit Criteria:** Seluruh test lama (`agent_stage_a_tests`, `agent_stage_b_tests`, `agent_cognitive_e2e`, `trace_viewer_tests`) tetap hijau + test integrasi baru `agent_nexus_tests` lulus.

---

### [ ] Phase 6 — Hardening, Contoh Adapter Zero-Rebuild, & Dokumentasi Developer
- **Deliverables:**
  - `modules/nexus/docs/nexus.md` — panduan developer lengkap (setara `docs/memory.md` dan `docs/runtime-engine.md`) mencakup cara menulis I/O adapter baru dalam Python / shell / C++ tanpa build ulang.
  - `modules/nexus/examples/` — contoh minimal zero-rebuild adapter (mis. skrip Python sederhana yang *live-attach* ke Unix socket, mengirim input, menerima streaming token, dan menerima `clock/update`).
  - Audit ketahanan & RAM:
    - Uji `LAM_MONOLITHIC=ON` static link penuh.
    - Uji adversarial: oversized frame, JSON korup, slow consumer (backpressure drop tanpa OOM), crash-loop subprocess (backoff berhenti di `max_restarts`), dan shutdown saat request/stream aktif.
- **Exit Criteria:** Seluruh CTest hijau, bebas warning, bebas FD/thread leak, dan zero-rebuild adapter terbukti berjalan tanpa kompilasi ulang `agent-app`.
