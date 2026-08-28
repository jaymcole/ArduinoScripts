# ac_controller — ESP32-S3 minisplit IR node

> **Scope note for humans and AI assistants:** this README describes **only** the
> `ac_controller.ino` firmware in this directory. Its parent repo
> (`ArduinoScripts`) is a shared grab-bag of unrelated Arduino sketches, so
> AC-controller docs live here, next to the sketch — not at the repo root. If you
> landed in `ArduinoScripts` looking for the AC system, this folder is the place.

Firmware for one node of a home minisplit (Mitsubishi) control system. Each node
is a Seeed **XIAO ESP32-S3** wired to an IR LED (to command its AC) and an IR
receiver (to watch the AC's original handheld remote). One node per AC unit.

## The larger system (3 components)

This firmware is the device tier of a three-part system. The other two live in
**sibling repositories**, normally checked out next to `ArduinoScripts`:

| Component | Repo | Role |
| --- | --- | --- |
| **Firmware** (this) | `ArduinoScripts/scripts/ac_controller/` | Runs on each AC node. Transmits IR to the AC; receives IR from the AC's remote and reports it. "Dumb" — no scheduling/UI logic. |
| **DesktopBridge** | `DesktopBridge/` (sibling) | Always-on Node/Express hub. Discovers nodes, holds *desired* state, proxies UI commands to nodes, receives observed-state pushes, serves the UI. Holds the shared auth token **server-side only**. |
| **ACController** | `ACController/` (sibling) | React/Vite web UI. Talks **only** to the bridge (never to nodes, never sees the token). |

```
                 ┌─────────────┐   POST /config (Bearer)    ┌──────────────┐  IR   ┌────┐
   React UI ───▶ │ DesktopBridge│ ─────────────────────────▶│ ac_controller│ ────▶ │ AC │
 (no token)  ◀── │   (Node)     │ ◀─── GET /health,/config ──│  (ESP32-S3)  │       └────┘
                 └─────────────┘   POST /observed (Bearer)   └──────────────┘  ▲ IR
                        ▲          ◀── the node pushes here ──────┘             │
                        └──────── mDNS _acctrl._tcp + POST /register ───── original remote
```

**Control path:** UI → bridge validates → `POST /config` to the node → node transmits IR.
**Observe path:** someone uses the physical remote → the node's IR receiver decodes it →
node `POST /observed` to the bridge → bridge stores it as `reportedConfig` → UI shows it.

## Hardware

- **Board:** Seeed XIAO ESP32-S3.
- **IR LED (transmit):** GPIO **7** (`kIrLedPin`).
- **IR receiver:** GPIO **44** (`kIrRecvPin`).
- **Status LED:** GPIO 21 / `LED_BUILTIN`, active-low (used by `POST /identify`).
- **External antenna is REQUIRED.** The onboard trace is nearly useless; without
  the clip-on u.FL antenna, RSSI is ~ -82 dBm and WiFi is unusably flaky
  (auth-expire / no-AP-found storms). See the boot `[wifi] … RSSI` log line.

## HTTP endpoints the node serves (port 80)

| Method | Path | Auth | Purpose |
| --- | --- | --- | --- |
| GET | `/health` | none | Liveness + `{id,location,firmware,schema,ip,rssi,uptimeSec,configId,applied}`. Bridge polls this. |
| GET | `/config` | Bearer | Last applied/observed config `{configId,applied,config}`. Bridge polls this. |
| POST | `/config` | Bearer | Apply + transmit a schema-v1 config. |
| POST | `/resend` | Bearer | Re-transmit the last config. |
| POST | `/identify` | Bearer | Blink the status LED. |
| GET | `/` | none | Minimal human status page. |

## What the node calls on the bridge

- `POST /register` (Bearer) — on boot + ~5 min heartbeat: `{id,location,ip,firmware,schema,configId}`.
- `POST /observed` (Bearer) — the instant it decodes a remote frame: `{id,configId,config}`.

**The bridge address is not hardcoded.** The node *learns* it from the source IP
of any token-authenticated request the bridge makes to it, plus the bridge's
`X-Bridge-Port` header. So `kBridgeUrl` was removed; there's nothing to update
when the bridge's IP changes. (Reason: ESP32 `HTTPClient` resolves names via
router DNS, which can't answer mDNS `.local`, so a hostname wasn't an option.)

## Config schema (v1) — shared vocabulary with the bridge

```jsonc
{
  "schema": 1,
  "power": "on",       // "on" | "off"                                     (required)
  "mode": "cool",      // "auto"|"cool"|"heat"|"dry"                       (required when on)
  "temp": 21,          // 16–31 °C integer                                (required when on)
  "fan": "auto",       // "auto" | "1".."4"                               (optional)
  "vaneVert": "auto",  // "auto" | "1".."5" | "swing"                     (optional)
  "vaneHoriz": "auto"  // "left"|"mleft"|"middle"|"mright"|"right"|"wide"|"auto" (optional)
}
```
Observed frames may also carry firmware-only values (`fan:"silent"`, `mode:"fan"`)
that the bridge validator rejects on a *push* — they're fine as *reported* state.

## Design decisions & gotchas (read before changing)

- **Inert on boot:** the last config is persisted for read-back but is **not**
  auto-transmitted at power-on (a blip must not turn the AC on at 3am). The
  bridge deliberately does **not** re-assert on reboot either.
- **IR is fire-and-forget** — the AC never ACKs. Reconciliation is the model.
- **Poll gently:** the ESP32 has few TCP sockets; frequent polling exhausts them
  and stalls the node. The bridge polls slowly (~15s) and the low-latency path is
  the node's `POST /observed` push. `WiFi.setSleep(false)` avoids modem-sleep spikes.
- **Unique `kDeviceId` per board (critical for multi-node fleets):** `kDeviceId`
  is the bridge registry key, the mDNS hostname, and the `/observed` id. Flashing
  the same id to two boards collides them. Give each board a unique id + `kLocation`.
- **IR cross-talk:** if two nodes are within IR line-of-sight, one's transmit can
  be captured by the other's receiver and mis-reported. Fine if each AC is in its
  own room.

## Build & flash

- **Arduino IDE**, board "XIAO_ESP32S3". Libraries: **IRremoteESP8266**,
  **ArduinoJson v7**. WiFi/secrets come from `../secrets/secrets.h` (`SECRET_SSID`,
  `SECRET_PASSWORD`, `SECRET_AC_TOKEN`, …). Per-board identity (`kDeviceId`,
  `kLocation`) is set near the top of the sketch.
- **Firmware changes require a reflash to take effect** — always **bump
  `FIRMWARE_VERSION`** so the running version (shown in the UI via `/health`) is
  trustworthy.

## Diagnostics

Boot serial prints `[boot] reset reason`, a `[wifi]` event log (associate /
got-IP with RSSI / disconnect reason codes), connect time, and a `[probe]` block.
Push/register failures log the target URL + WiFi status/RSSI. These exist because
the connectivity bring-up was genuinely painful (mDNS, Windows Firewall, sockets,
antenna); keep them.
