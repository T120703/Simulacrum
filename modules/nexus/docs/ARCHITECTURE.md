# Simulacrum Nexus Architecture

`modules/nexus` (`Simulacrum::Nexus`, namespace `simulacrum::nexus`) is the Universal I/O Hub and Unified Clock & Temporal Scheduler for Simulacrum. It supports adding I/O channels (TUI, audio/STT/TTS, GUI, bots, hardware sensors, and external MCP servers) without rebuilding `agent-app` or `modules/nexus`, while remaining compatible with static monolithic builds (`LAM_MONOLITHIC=ON`).

## 1. Strict Acyclic Dependency DAG

```text
Level 0: primitives/clock-core        -> Simulacrum::NexusClock     (C++17 STL + Threads only)
Level 1: primitives/io-protocol       -> Simulacrum::NexusProtocol  (NexusClock + nlohmann_json)
Level 2: primitives/transport-core    -> Simulacrum::NexusTransport (NexusProtocol + POSIX pipe/socket)
Level 3: primitives/mcp-bridge        -> Simulacrum::NexusMcp       (NexusTransport)
Level 4: orchestration/nexus-runtime  -> Simulacrum::NexusCore      (all primitives above)
Facade : modules/nexus                -> Simulacrum::Nexus          (public umbrella headers)
```

Core primitives MUST NOT depend on `llama.cpp`, `sqlite3`, `ncurses`, or `dlopen()`.

## 2. Zero-Rebuild Extensibility Model

Because `agent-app` builds as a static monolithic binary on edge targets, Nexus supports three attachment modes through a unified `IoEnvelope` contract:

1. In-process typed C++ move queues (`InProcessTransport`).
2. Drop-in manifests (`config/nexus.d/*.json`) that dynamically spawn/attach or detach external adapters on clock-driven scans.
3. Live-attach listener (`UnixSocketListener`) for external processes connecting locally and joining message routing and clock subscriptions.

## 3. Unified Clock Semantics (`clock-core`)

- Every `ClockStamp` carries `wall_ms` (Unix UTC epoch ms) and `monotonic_ms` (steady-clock ms).
- `IClock` abstracts `SystemClock` and deterministic `ManualClock`.
- `TimerScheduler` consolidates one-shot timers, periodic ticks with missed-tick coalescing, wall deadlines, idle watchers (`IdleReached` / `ActivityResumed`), and day-part transitions. It supports an optional background driver and deterministic `poll_due()`.

## 4. Wire Protocol & Framing

### 4.1 Control & Text Plane (JSON-RPC 2.0)

- `Ndjson`: one UTF-8 JSON-RPC 2.0 object terminated by `\n` (MCP `stdio` compatible).
- `ContentLength`: `Content-Length: <N>\r\n\r\n<JSON>` (LSP style).

### 4.2 Handshake (`nexus/hello`)

External Nexus endpoints initiate connection with a JSON-RPC request:

```json
{
  "jsonrpc": "2.0",
  "id": "1",
  "method": "nexus/hello",
  "params": {
    "endpoint_id": "adapter.example",
    "display_name": "Example I/O",
    "protocol_version": "1.0",
    "auth_token": "",
    "roles": ["user_io", "tool_provider"],
    "input_modalities": ["text"],
    "output_modalities": ["text"],
    "supports_streaming": true,
    "supports_proactive_push": true,
    "event_subscriptions": ["chat/*", "outbox/*"],
    "clock": {
      "tick_interval_ms": 1000,
      "events": ["idle_reached", "daypart_changed"],
      "idle_threshold_ms": 60000
    },
    "tools": [],
    "resources": [],
    "prompts": []
  }
}
```

Standard MCP servers (`"protocol": "mcp"`) use `initialize` → `notifications/initialized` → `tools/list` / `resources/list` and are normalized into `EndpointCapabilities`.

### 4.3 Clock Notification (`clock/update`)

```json
{
  "jsonrpc": "2.0",
  "method": "clock/update",
  "params": {
    "kind": "tick",
    "seq": 42,
    "wall_ms": 1796874360000,
    "monotonic_ms": 120500,
    "delta_ms": 1000,
    "tag": "endpoint:adapter.example",
    "session_id": "",
    "day_part": "morning",
    "idle_duration_ms": 0
  }
}
```

### 4.4 Binary Stream Plane (`BinaryMux` — 16-Byte Fixed Header)

Used for raw PCM audio (`AudioChunk`) and binary blobs without base64 inflation:

- Bytes `0..3`: Magic `0x4E 0x58 0x42 0x31` (`NXB1`).
- Byte `4`: Frame type (`0x01` JSON-RPC UTF-8, `0x02` AudioPcm float32, `0x03` BinaryBlob).
- Byte `5`: Flags (`bit 0` = `is_final`).
- Bytes `6..7`: Reserved / channels (`uint16_t` little-endian).
- Bytes `8..11`: Stream/correlation hash or sample rate (`uint32_t` little-endian).
- Bytes `12..15`: Payload byte length (`uint32_t` little-endian, bounded by `max_frame_bytes`).

## 5. Manifest Schema (`config/nexus.d/*.json`)

```json
{
  "id": "io.example",
  "enabled": true,
  "protocol": "nexus-jsonrpc",
  "transport": {
    "type": "subprocess_stdio",
    "command": "python3",
    "args": ["adapters/example.py"],
    "working_dir": ".",
    "framing": "ndjson"
  },
  "auto_restart": true,
  "restart_backoff_ms": 1000,
  "max_restarts": 5,
  "max_risk_tier": "read_only"
}
```

## 6. Concurrency & Safety Invariants

- Internal mutexes are released before invoking user/endpoint callbacks.
- All queues and frame buffers are strictly bounded (`max_queue_depth`, `max_frame_bytes`, default 4 MiB).
- Every incoming tool/action request passes `PolicyHook` and `max_risk_tier` validation in `NexusHub`.
