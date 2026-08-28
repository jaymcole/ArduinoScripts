/*
 * ESP32-C6 AC Controller — "dumb" IR transmitter for a Mitsubishi minisplit.
 * Targets: Seeed Studio XIAO ESP32-C6 (IR LED on D8/GPIO19, IR receiver on
 *          D7/GPIO17) and Mitsubishi SG15H / MSZ-FH09NA.
 *
 * Role: accept a full AC config object from the desktop bridge and transmit
 *       it over IR, AND watch the AC's original remote via an IR receiver so
 *       manual remote presses are decoded and recorded as the unit's reported
 *       state. All intelligence (scheduling, scenes, history, UI) lives in the
 *       bridge; this unit transmits what it is told and reports what it last
 *       transmitted OR last observed from the remote. Observed frames are
 *       recorded but never re-transmitted (the AC already obeyed its remote),
 *       and are pushed to the bridge's POST /observed endpoint so the UI updates
 *       within a round-trip; the periodic GET /config reconcile is the backstop.
 *
 * Design decisions baked in here (see chat for rationale):
 *   - Discovery: advertises an mDNS service (_acctrl._tcp) with TXT metadata so
 *     the bridge finds this unit. The reverse (where this unit pushes) needs no
 *     hardcoded bridge address: it is LEARNED from the source IP + X-Bridge-Port
 *     header of the authenticated requests the bridge already makes here.
 *   - Auth: bearer token (SECRET_AC_TOKEN) required on every mutating call.
 *   - Config: versioned JSON schema; unknown/invalid fields are REJECTED with
 *     a 400 so misconfigurations are loud rather than silent.
 *   - Reboot: INERT on boot. The last config is persisted to flash for
 *     read-back/reconciliation but is NOT auto-transmitted (a power blip must
 *     not turn the AC on at 3am). Use POST /resend to replay it explicitly.
 *
 * Transmit reliability (full rationale in MitsubishiIrRmt.h):
 *   - The waveform is clocked out by the ESP32 RMT peripheral rather than
 *     bit-banged in software. On this single-core C6 the WiFi stack, lwIP,
 *     esp_timer and loop() all share one CPU, and a task switch landing inside a
 *     450us mark stretched it past the AC's decode tolerance — corrupting the
 *     frame with no error surfacing anywhere, since IRsend::send() returns void.
 *     RMT makes the timing immune to whatever the CPU is doing.
 *   - Every transmission is VERIFIED by listening to our own emission on the IR
 *     receiver and comparing the decoded 18 bytes against what we staged. That
 *     turns a silent failure into an observable one, and makes retrying cheap:
 *     if the readback is wrong the AC never accepted the frame and so never
 *     beeped, and the retry supplies the beep the user expected — not a second.
 *     That bargain depends on a receiver being fitted. Boards without one are
 *     detected (kIrReceiverMode) and send a single unverified burst instead:
 *     there, a failed readback proves nothing, so retrying would only re-command
 *     an AC that already obeyed — an extra beep per attempt, for no information.
 *   - Repeats within one burst are NOT "sending the command twice". They ride
 *     the protocol's own 15.5ms repeat gap, exactly as the physical remote does,
 *     so the AC collapses the burst into one command and one beep.
 *
 * IR remains fire-and-forget at the AC itself: verification proves we emitted a
 * clean frame, not that the AC's receiver saw it. The bridge still treats every
 * push as best-effort and reconciles against GET /config + configId.
 *
 * Library note: uses ArduinoJson v7 (JsonDocument). Install via Library Mgr.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>   // esp_reset_reason() for boot diagnostics
// esp_efuse_mac_get_default(): declared in esp_mac.h on ESP-IDF v5 (Arduino core
// 3.x) and in esp_system.h on the older 4.x cores, so include the newer header
// only where it exists rather than pinning this sketch to one core version.
#if __has_include(<esp_mac.h>)
  #include <esp_mac.h>
#endif
#include <WebServer.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRutils.h>
#include <ir_Mitsubishi.h>
#include "MitsubishiIrRmt.h"
#include "../secrets/secrets.h"

// --- Firmware identity ---
#define FIRMWARE_VERSION "1.4.0"
#define CONFIG_SCHEMA_VERSION 1

// --- WiFi / identity (from secrets.h) ---
const char* ssid       = SECRET_SSID;
const char* password   = SECRET_PASSWORD;
const char* kToken      = SECRET_AC_TOKEN;

// --- Device identity ---
// The device id is DERIVED FROM THE CHIP, not typed in here. It is read at
// runtime from the factory-burned eFuse MAC, so it is globally unique, survives
// every reflash, and — crucially — cannot be got wrong: flashing this sketch to
// the wrong board still produces that board's own id. A hardcoded id could be
// (and was) left pointing at another unit, which made the bridge hand one
// device's identity, schedules and commands to another.
//
// Filled in by initDeviceIdentity() before anything reports an id.
char kDeviceId[16] = "";   // "ac-" + 12 hex digits + NUL
char kMacHex[13]   = "";   // bare lowercase MAC, no separators
char kHostname[32] = "";   // mDNS name; human-readable, from kLocation

// Location IS still hardcoded: it is the human label ("which room is this?"),
// which the chip cannot know. With the id now opaque, this is what names the
// unit in the UI, so keep it meaningful and unique per device.
const char* kLocation   = "master-bedroom";

// The id this unit reported BEFORE the move to chip-derived ids. Sent to the
// bridge as "legacyId" so it can carry this device's stored config and its
// place in every schedule onto the new id, instead of treating a reflash as a
// brand-new device and stranding them on an id nothing answers to.
//
// Set this to whatever this specific unit used to be called, flash once, and
// confirm the bridge logs `register_migrated`. It can be set to nullptr (or
// left as-is, harmlessly) on any unit that has already migrated.
const char* kLegacyDeviceId = "ac-master-bedroom";

// Result of reading our own emission back off the IR receiver. Declared this far
// up — above every function definition, not beside verifyEmission() — because
// Arduino injects its generated function prototypes immediately above the FIRST
// function in the sketch. A type named in a prototype has to already exist at
// that point, or the injected prototype fails to parse.
enum VerifyOutcome {
  kVerifyMatch,      // heard our exact frame back
  kVerifyMismatch,   // heard a Mitsubishi frame, but not the one we sent
  kVerifyGarbled,    // heard something that didn't decode as a Mitsubishi frame
  kVerifyNoCapture,  // heard nothing at all
};

// Whether this board has the IR receiver populated. Not every unit in the fleet
// does, and the receiver is what makes transmit verification possible at all —
// see the kIrReceiverMode note below. Declared up here for the same reason as
// VerifyOutcome above.
enum IrReceiverMode {
  kIrReceiverAuto,     // probe the pin at boot, then trust what we actually hear
  kIrReceiverPresent,  // force on  (probe is wrong / receiver added later)
  kIrReceiverAbsent,   // force off (board is known to have no receiver)
};

// Read the chip's eFuse MAC and build this unit's identity from it. Uses the
// eFuse directly rather than WiFi.macAddress() so the id exists before the
// radio is up — boot logs, and any early failure path, can name the unit.
void initDeviceIdentity() {
  uint8_t mac[6] = {0};
  esp_efuse_mac_get_default(mac);
  snprintf(kMacHex, sizeof(kMacHex), "%02x%02x%02x%02x%02x%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  snprintf(kDeviceId, sizeof(kDeviceId), "ac-%s", kMacHex);
  // Keep the .local name readable and unchanged across this migration: it was
  // "ac-<location>" when the id was hardcoded, so derive it from the location
  // rather than the (now opaque) id. Existing bookmarks keep working.
  snprintf(kHostname, sizeof(kHostname), "ac-%s", kLocation);
}

// The bridge's base URL is NOT hardcoded. It is learned at runtime from the
// authenticated requests the bridge already makes to this unit: the source IP of
// any token-authenticated request is a reachable address for the bridge, and the
// bridge stamps its listening port in an "X-Bridge-Port" header. This survives
// bridge IP changes with no reflash, and — because only requests bearing the
// correct token update it — a device can't be tricked into pushing elsewhere.
// Empty until the first authenticated poll arrives (typically within one
// reconcile interval of boot); pushes are simply skipped until then, and the
// bridge's own GET /config poll is the backstop for anything observed meanwhile.
String   bridgeBaseUrl = "";
// Fallback port if a poll somehow omits the X-Bridge-Port header.
const uint16_t kDefaultBridgePort = 3000;

// --- IR SENDER CONFIGURATION ---
// Use the XIAO board's physical pin alias (D8) rather than a raw GPIO number so
// the sketch stays portable across XIAO boards: D8 = GPIO7 on the ESP32-S3 and
// GPIO19 on the ESP32-C6. Hardcoding raw GPIO numbers breaks when swapping
// boards (e.g. GPIO44 does not exist on the C6).
const uint16_t kIrLedPin = D8;

// `ac` below is a state builder only, never a transmitter, so it is constructed
// on a dummy pin and never begin()'d — exactly like the decoder instance. This
// keeps IRsend's software bit-banger away from the real IR LED, which belongs
// to the RMT transmitter.
const uint16_t kIrStatePin = 0;

// --- Transmit reliability tuning ---
// Frames per burst = repeats + 1. The physical remote sends 2 frames per press
// (repeats == 1), so that is the faithful default for a first attempt. A retry
// escalates: the first attempt demonstrably failed, so there is no beep to
// double and extra frames are pure upside against range or ambient-IR misses.
const uint16_t kIrRepeatsFirst = 1;   // 2 frames, ~420ms
const uint16_t kIrRepeatsRetry = 3;   // 4 frames, ~840ms
const uint8_t  kIrMaxAttempts  = 3;   // worst case ~2.3s inside the HTTP handler
// NOTE: the receiver sits inches from the LED, so readback could in principle be
// distorted by saturation rather than by a real fault. If GET /health shows
// tx.noCapture climbing on commands the AC visibly obeyed, that is what is
// happening: set kIrMaxAttempts to 1, which keeps verification as pure telemetry
// and stops it from retrying (and so double-beeping) on a false negative.
// How long to wait for our own emission to come back through the IR receiver.
// A burst ends with a 15.5ms gap, so the capture has normally already closed by
// the time the send returns and this window is never fully spent.
const uint16_t kIrVerifyWindowMs = 60;
// Ignore captures for this long after a burst, so a self-echo that verification
// did not consume can't be mistaken for a press on the AC's own remote.
const uint16_t kIrSelfEchoGuardMs = 150;

// --- IR RECEIVER CONFIGURATION ---
// Physical pin "RX"/"D7" on the XIAO (D7 = GPIO44 on the ESP32-S3, GPIO17 on the
// ESP32-C6). This lets the unit "watch" the AC's original remote: whatever the
// human presses on the remote, we decode and record as the unit's reported state
// so the bridge (and thus the UI) learns the real machine state on its next
// reconcile poll. Using the D7 alias keeps it board-portable.
const uint16_t kIrRecvPin        = D7;
const uint16_t kCaptureBufferSize = 1024;
const uint8_t  kIrRecvTimeoutMs   = 15;

// Not every board has that receiver populated, and transmit verification reads
// our own emission back through it. On a board without one the readback can
// never succeed, so every command burned all kIrMaxAttempts — 10 frames and
// ~1.9s in the HTTP handler instead of 2 frames and ~340ms — and each retry was
// a fresh command to an AC that had already obeyed the first burst, so the user
// heard it beep once per attempt. It also reported every command as unverified
// forever, which buries a real fault on the boards that do have a receiver.
//
// AUTO settles it without a per-board edit: probe the pin at boot, then let what
// we actually hear override the probe in both directions. Force it either way
// here for a board you know.
const IrReceiverMode kIrReceiverMode = kIrReceiverAuto;

// Give up on verification after this many consecutive commands that heard
// nothing at all, when nothing has EVER been captured since boot. That second
// condition is what makes this safe: a receiver that has decoded even one frame
// is demonstrably there, so a run of silent bursts on it is a real fault worth
// retrying, not absent hardware.
const uint8_t kIrSilentBurstsGiveUp = 3;

// Runtime receiver state. `irEverCaptured` is the evidence that outranks the
// boot probe: hearing anything at all proves a receiver exists.
bool    irReceiverPresent = false;  // set by setup(); gates verification
bool    irEverCaptured    = false;  // any IR decoded since boot
uint8_t irSilentBursts    = 0;      // consecutive bursts that heard nothing

// Onboard user LED for POST /identify (XIAO ESP32-S3 user LED is GPIO 21,
// active LOW). Falls back to LED_BUILTIN if the board defines one.
#ifdef LED_BUILTIN
const uint8_t kStatusLedPin = LED_BUILTIN;
#else
const uint8_t kStatusLedPin = 21;
#endif
const bool kStatusLedActiveLow = true;

// Builds and holds the 18-byte Mitsubishi frame. Never transmits: MitsubishiIrRmt
// owns the IR LED, and calling ac.send() would hand the pin back to the software
// bit-banger this firmware exists to avoid.
IRMitsubishiAC ac(kIrStatePin);

// The actual transmitter: hardware-timed RMT output on the IR LED pin.
MitsubishiIrRmt irTx(kIrLedPin);

// IR receiver + a decode-only AC object. The decoder is a SEPARATE instance
// (dummy pin 0, never transmits) so decoding a captured frame can never disturb
// the transmit object `ac`'s staged state.
IRrecv irrecv(kIrRecvPin, kCaptureBufferSize, kIrRecvTimeoutMs, true);
decode_results irResults;
IRMitsubishiAC acDecoder(0);

WebServer server(80);
Preferences prefs;

// --- Persisted / runtime state ---
String   lastConfigJson = "";   // canonical JSON of the last applied config
uint32_t configId       = 0;    // increments on every successful /config push
bool     hasAppliedConfig = false; // false until a config is transmitted this boot

// --- Transmit telemetry (exposed via GET /health) ---
uint32_t txBurstsTotal     = 0;  // logical commands transmitted
uint32_t txAttemptsTotal   = 0;  // individual bursts, retries included
uint32_t txRetriesTotal    = 0;  // attempts beyond the first
uint32_t txUnverifiedTotal = 0;  // commands that never verified — the one to watch
uint32_t txNoCaptureTotal  = 0;  // attempts where we heard nothing back
uint32_t txMismatchTotal   = 0;  // attempts where the readback differed
uint32_t lastTxDurationUs  = 0;
int32_t  lastTxOverrunUs   = 0;
uint8_t  lastTxAttempts    = 0;
bool     lastTxVerified    = false;
unsigned long lastTxEndMs  = 0;

// --- Heartbeat bookkeeping ---
const unsigned long kHeartbeatIntervalMs = 5UL * 60UL * 1000UL; // 5 min
unsigned long lastHeartbeatMs = 0;

// ---------------------------------------------------------------------------
// Auth
// ---------------------------------------------------------------------------
bool isAuthorized() {
  if (!server.hasHeader("Authorization")) return false;
  String h = server.header("Authorization");
  String expected = String("Bearer ") + kToken;
  return h == expected;
}

// Learn where the bridge lives from an incoming request: its source IP is a
// reachable address for it, and it stamps its listening port in X-Bridge-Port.
// Called only for AUTHENTICATED requests, so only the token holder can set the
// push target (an unauthed /health probe can't redirect our pushes).
void learnBridgeAddress() {
  IPAddress rip = server.client().remoteIP();
  if ((uint32_t)rip == 0) return; // client already gone / unknown
  uint16_t port = kDefaultBridgePort;
  if (server.hasHeader("X-Bridge-Port")) {
    long p = server.header("X-Bridge-Port").toInt();
    if (p > 0 && p <= 65535) port = (uint16_t)p;
  }
  String candidate = String("http://") + rip.toString() + ":" + port;
  if (candidate != bridgeBaseUrl) {
    bridgeBaseUrl = candidate;
    Serial.printf("Learned bridge address: %s\n", bridgeBaseUrl.c_str());
  }
}

bool requireAuth() {
  if (isAuthorized()) {
    learnBridgeAddress();
    return true;
  }
  server.send(401, "application/json",
              "{\"ok\":false,\"error\":\"unauthorized\"}");
  return false;
}

// ---------------------------------------------------------------------------
// Config field parsing (string -> library constant). Returns true on success.
// ---------------------------------------------------------------------------
bool parsePower(const String& v, bool& out) {
  if (v == "on")  { out = true;  return true; }
  if (v == "off") { out = false; return true; }
  return false;
}

bool parseMode(const String& v, uint8_t& out) {
  if (v == "auto") { out = kMitsubishiAcAuto; return true; }
  if (v == "cool") { out = kMitsubishiAcCool; return true; }
  if (v == "heat") { out = kMitsubishiAcHeat; return true; }
  if (v == "dry")  { out = kMitsubishiAcDry;  return true; }
  return false;
}

// Fan: "auto" or speeds "1".."4". (Library clamps; we validate up front.)
bool parseFan(const String& v, uint8_t& out) {
  if (v == "auto") { out = kMitsubishiAcFanAuto; return true; }
  if (v.length() == 1 && v[0] >= '1' && v[0] <= '4') {
    out = (uint8_t)(v[0] - '0');
    return true;
  }
  return false;
}

// Vertical vane: "auto", "1".."5", or "swing".
bool parseVaneVert(const String& v, uint8_t& out) {
  if (v == "auto")  { out = kMitsubishiAcVaneAuto; return true; }
  if (v == "swing") { out = 7; /* auto-move */ return true; }
  if (v.length() == 1 && v[0] >= '1' && v[0] <= '5') {
    out = (uint8_t)(v[0] - '0');
    return true;
  }
  return false;
}

// Horizontal wide vane: left|mleft|middle|mright|right|wide|auto.
bool parseVaneHoriz(const String& v, uint8_t& out) {
  if (v == "left")   { out = 1; return true; }
  if (v == "mleft")  { out = 2; return true; }
  if (v == "middle") { out = 3; return true; }
  if (v == "mright") { out = 4; return true; }
  if (v == "right")  { out = 5; return true; }
  if (v == "wide")   { out = 6; return true; }
  if (v == "auto")   { out = 8; return true; }
  return false;
}

// Whitelist of accepted top-level keys; anything else -> reject.
bool isKnownKey(const String& k) {
  return k == "schema" || k == "power" || k == "mode" || k == "temp" ||
         k == "fan"    || k == "vaneVert" || k == "vaneHoriz";
}

// ---------------------------------------------------------------------------
// Is the IR receiver actually populated on this board?
//
// A TSOP-style receiver idles its output HIGH and holds the pin there against
// the ESP32's internal pulldown; an unpopulated header has nothing to fight the
// pulldown, so the pin reads LOW. Sampled repeatedly rather than once because a
// receiver that happens to be seeing IR right now (a remote in use, sunlight)
// drives its output LOW in bursts, and one unlucky read must not condemn it.
//
// Must run BEFORE irrecv.enableIRIn(), which takes the pin over.
// ---------------------------------------------------------------------------
bool probeIrReceiver() {
  pinMode(kIrRecvPin, INPUT_PULLDOWN);
  delay(5); // let the pin settle after the mode change
  for (uint8_t i = 0; i < 25; i++) {
    if (digitalRead(kIrRecvPin) == HIGH) return true;
    delay(2);
  }
  return false;
}

// ---------------------------------------------------------------------------
// Transmit + verify
//
// The IR receiver that watches the AC's original remote doubles as a readback
// channel for our own emissions. After a burst we decode what we just heard and
// compare it byte-for-byte against the frame we staged. If it doesn't match, the
// AC didn't accept the frame either — which means it never beeped, so retrying
// costs nothing the user can hear.
// ---------------------------------------------------------------------------
const char* verifyOutcomeStr(VerifyOutcome o) {
  switch (o) {
    case kVerifyMatch:     return "verified";
    case kVerifyMismatch:  return "MISMATCH";
    case kVerifyGarbled:   return "GARBLED";
    default:               return "NO CAPTURE";
  }
}

// Read back the burst we just emitted and judge it against `want`.
VerifyOutcome verifyEmission(const uint8_t* want) {
  VerifyOutcome outcome = kVerifyNoCapture;
  const unsigned long deadline = millis() + kIrVerifyWindowMs;
  while ((long)(millis() - deadline) < 0) {
    if (irrecv.decode(&irResults)) {
      // Anything at all decoding here proves a receiver is wired up, whatever
      // the boot probe concluded and whatever the frame turns out to contain.
      irEverCaptured = true;
      if (irResults.decode_type != decode_type_t::MITSUBISHI_AC ||
          irResults.bits != MitsubishiIrRmt::kStateLength * 8) {
        outcome = kVerifyGarbled;
      } else if (memcmp(irResults.state, want,
                        MitsubishiIrRmt::kStateLength) != 0) {
        outcome = kVerifyMismatch;
      } else {
        outcome = kVerifyMatch;
      }
      break;
    }
    delay(1);
  }
  // Always leave the receiver armed and empty. A capture left sitting here would
  // be picked up by loop() and recorded as a remote press that never happened.
  irrecv.resume();
  return outcome;
}

// Transmit `want` until we can prove it went out cleanly, up to kIrMaxAttempts.
// Records the outcome in the tx telemetry globals and returns true if verified.
bool transmitVerified(const uint8_t* want) {
  bool verified = false;
  uint8_t attempt = 0;

  txBurstsTotal++;

  // No receiver: send once, exactly as the physical remote does, and don't
  // pretend to check. Retrying here would re-command an AC that already obeyed
  // (an audible extra beep per attempt), and counting these as "unverified"
  // would report every command on this board as a failure.
  if (!irReceiverPresent) {
    irTx.send(want, kIrRepeatsFirst);
    txAttemptsTotal++;
    lastTxDurationUs = irTx.lastDurationUs();
    lastTxOverrunUs  = irTx.lastOverrunUs();
    lastTxEndMs      = millis();
    lastTxAttempts   = 1;
    lastTxVerified   = false;
    Serial.printf("[irtx] sent %u frames, %luus (%+ldus vs expected) -> UNVERIFIED "
                  "(no IR receiver on this board)\n",
                  (unsigned)(kIrRepeatsFirst + 1),
                  (unsigned long)lastTxDurationUs, (long)lastTxOverrunUs);
    return false;
  }

  for (attempt = 1; attempt <= kIrMaxAttempts; attempt++) {
    const uint16_t repeats = (attempt == 1) ? kIrRepeatsFirst : kIrRepeatsRetry;

    // Arm the receiver first, so the only thing it can be holding afterwards is
    // this burst. The receiver stays ENABLED across the send on purpose: hearing
    // ourselves is now the readback channel, not something to suppress.
    irrecv.resume();
    irTx.send(want, repeats);

    txAttemptsTotal++;
    if (attempt > 1) txRetriesTotal++;
    lastTxDurationUs = irTx.lastDurationUs();
    lastTxOverrunUs  = irTx.lastOverrunUs();

    const VerifyOutcome outcome = verifyEmission(want);
    lastTxEndMs = millis();
    if (outcome == kVerifyNoCapture) txNoCaptureTotal++;
    if (outcome == kVerifyMismatch || outcome == kVerifyGarbled) txMismatchTotal++;

    Serial.printf("[irtx] attempt %u/%u: %u frames, %luus (%+ldus vs expected) -> %s\n",
                  attempt, kIrMaxAttempts, (unsigned)(repeats + 1),
                  (unsigned long)lastTxDurationUs, (long)lastTxOverrunUs,
                  verifyOutcomeStr(outcome));

    if (outcome == kVerifyMatch) {
      verified = true;
      break;
    }
  }

  if (!verified) {
    txUnverifiedTotal++;
    Serial.printf("[irtx] WARNING: command never verified after %u attempts\n",
                  kIrMaxAttempts);
  }

  // Silence that never breaks is the signature of a receiver that isn't there.
  // Only ever concluded when NOTHING has been captured since boot — one decoded
  // frame, from our own emission or from the AC's remote, proves the hardware
  // exists and makes a silent run a fault worth retrying instead.
  if (verified || irEverCaptured) {
    irSilentBursts = 0;
  } else if (++irSilentBursts >= kIrSilentBurstsGiveUp
             && kIrReceiverMode == kIrReceiverAuto) {
    irReceiverPresent = false;
    Serial.printf("[irtx] %u commands heard nothing back and nothing has been captured "
                  "since boot: treating this board as having no IR receiver. "
                  "Verification off, sends are single-burst from here. A decoded "
                  "frame at any point turns it back on.\n",
                  irSilentBursts);
  }

  lastTxAttempts = verified ? attempt : kIrMaxAttempts;
  lastTxVerified = verified;
  return verified;
}

// ---------------------------------------------------------------------------
// Apply a parsed config to the IR AC object and transmit. On success, stores
// the canonical JSON + bumps configId. On failure, fills err and changes
// nothing. `transmit` lets /resend reuse this without re-validating a body.
// ---------------------------------------------------------------------------
bool applyConfigDoc(JsonDocument& doc, String& err) {
  // Reject unknown keys so a typo (e.g. "temperature") fails loudly.
  for (JsonPair kv : doc.as<JsonObject>()) {
    if (!isKnownKey(kv.key().c_str())) {
      err = String("unknown field: ") + kv.key().c_str();
      return false;
    }
  }

  if (!doc["schema"].is<int>() || doc["schema"].as<int>() != CONFIG_SCHEMA_VERSION) {
    err = "missing or unsupported schema version";
    return false;
  }
  if (!doc["power"].is<const char*>()) {
    err = "missing 'power' (on|off)";
    return false;
  }

  bool power;
  if (!parsePower(doc["power"].as<String>(), power)) {
    err = "invalid 'power' (on|off)";
    return false;
  }

  // Defaults for optional fields when powered on.
  uint8_t mode = kMitsubishiAcCool;
  float   temp = 21.0;
  uint8_t fan  = kMitsubishiAcFanAuto;
  uint8_t vaneV = kMitsubishiAcVaneAuto;
  uint8_t vaneH = 8; // auto

  if (power) {
    // When on, mode + temp are required; vanes/fan optional.
    if (!doc["mode"].is<const char*>() || !parseMode(doc["mode"].as<String>(), mode)) {
      err = "invalid or missing 'mode' (auto|cool|heat|dry)";
      return false;
    }
    if (!doc["temp"].is<float>() && !doc["temp"].is<int>()) {
      err = "missing 'temp' (16-31)";
      return false;
    }
    temp = doc["temp"].as<float>();
    if (temp < 16.0 || temp > 31.0) {
      err = "'temp' out of range (16-31)";
      return false;
    }
    if (doc["fan"].is<const char*>() && !parseFan(doc["fan"].as<String>(), fan)) {
      err = "invalid 'fan' (auto|1-4)";
      return false;
    }
    if (doc["vaneVert"].is<const char*>() &&
        !parseVaneVert(doc["vaneVert"].as<String>(), vaneV)) {
      err = "invalid 'vaneVert' (auto|1-5|swing)";
      return false;
    }
    if (doc["vaneHoriz"].is<const char*>() &&
        !parseVaneHoriz(doc["vaneHoriz"].as<String>(), vaneH)) {
      err = "invalid 'vaneHoriz' (left|mleft|middle|mright|right|wide|auto)";
      return false;
    }
  }

  // --- Everything validated: build the IR state and transmit. ---
  if (power) {
    ac.on();
    ac.setMode(mode);
    ac.setTemp(temp);
    ac.setFan(fan);
    ac.setVane(vaneV);
    ac.setWideVane(vaneH);
  } else {
    ac.off();
  }
  // Hardware-timed transmit, then read our own emission back to confirm it.
  // An unverified command still counts as applied — the frame did go out, we
  // just couldn't prove it landed — but the caller is told so it can react.
  transmitVerified(ac.getRaw());

  // Persist a canonical copy for read-back / reconciliation.
  String canonical;
  serializeJson(doc, canonical);
  lastConfigJson = canonical;
  hasAppliedConfig = true;
  configId++;

  prefs.putString("lastConfig", lastConfigJson);
  prefs.putUInt("configId", configId);

  Serial.printf("Applied config #%u: %s\n", configId, lastConfigJson.c_str());
  return true;
}

// ---------------------------------------------------------------------------
// HTTP handlers
// ---------------------------------------------------------------------------
void handleConfigPost() {
  if (!requireAuth()) return;
  if (!server.hasArg("plain")) {
    server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"empty body\"}");
    return;
  }

  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, server.arg("plain"));
  if (e) {
    server.send(400, "application/json",
                String("{\"ok\":false,\"error\":\"invalid json: ") + e.c_str() + "\"}");
    return;
  }

  String err;
  if (!applyConfigDoc(doc, err)) {
    server.send(400, "application/json",
                String("{\"ok\":false,\"error\":\"") + err + "\"}");
    return;
  }

  // Report whether the emission was confirmed on the wire, so the bridge can
  // flag (or re-push) a command that went out but could not be verified.
  server.send(200, "application/json",
              String("{\"ok\":true,\"configId\":") + configId +
              ",\"verified\":" + (lastTxVerified ? "true" : "false") +
              ",\"attempts\":" + lastTxAttempts + "}");
}

void handleConfigGet() {
  if (!requireAuth()) return;
  String body = "{\"ok\":true,\"configId\":" + String(configId) +
                ",\"applied\":" + (hasAppliedConfig ? "true" : "false") +
                ",\"config\":" + (lastConfigJson.length() ? lastConfigJson : "null") + "}";
  server.send(200, "application/json", body);
}

// Health is intentionally UNauthed (no secrets in it) so the bridge and mDNS
// browsing can cheaply probe liveness.
void handleHealth() {
  JsonDocument doc;
  doc["ok"]        = true;
  doc["id"]        = kDeviceId;
  doc["mac"]       = kMacHex;
  doc["location"]  = kLocation;
  doc["firmware"]  = FIRMWARE_VERSION;
  doc["schema"]    = CONFIG_SCHEMA_VERSION;
  doc["ip"]        = WiFi.localIP().toString();
  doc["rssi"]      = WiFi.RSSI();
  doc["uptimeSec"] = (uint32_t)(millis() / 1000);
  doc["configId"]  = configId;
  doc["applied"]   = hasAppliedConfig;

  // Transmit health. `unverified` is the number that matters: commands the
  // bridge was told about that we could not prove ever made it onto the wire.
  // `lastOverrunUs` should stay near zero — a large value means even the RMT
  // output was delayed, which points at something far more serious than jitter.
  JsonObject tx = doc["tx"].to<JsonObject>();
  tx["bursts"]         = txBurstsTotal;
  tx["attempts"]       = txAttemptsTotal;
  tx["retries"]        = txRetriesTotal;
  tx["unverified"]     = txUnverifiedTotal;
  tx["noCapture"]      = txNoCaptureTotal;
  tx["mismatch"]       = txMismatchTotal;
  tx["lastVerified"]   = lastTxVerified;
  tx["lastAttempts"]   = lastTxAttempts;
  tx["lastDurationUs"] = lastTxDurationUs;
  tx["lastOverrunUs"]  = lastTxOverrunUs;
  // Whether verification is even possible here. Without it `unverified` stays 0
  // by design rather than counting every command, so a consumer must read this
  // before concluding anything from the counters above.
  tx["verifyCapable"]  = irReceiverPresent;

  String body;
  serializeJson(doc, body);
  server.send(200, "application/json", body);
}

void handleIdentify() {
  if (!requireAuth()) return;
  Serial.println("Identify: blinking status LED.");
  for (int i = 0; i < 10; i++) {
    digitalWrite(kStatusLedPin, kStatusLedActiveLow ? LOW : HIGH);
    delay(150);
    digitalWrite(kStatusLedPin, kStatusLedActiveLow ? HIGH : LOW);
    delay(150);
  }
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleResend() {
  if (!requireAuth()) return;
  if (!hasAppliedConfig || lastConfigJson.length() == 0) {
    server.send(409, "application/json",
                "{\"ok\":false,\"error\":\"no config to resend\"}");
    return;
  }
  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, lastConfigJson);
  if (e) {
    server.send(500, "application/json",
                "{\"ok\":false,\"error\":\"stored config corrupt\"}");
    return;
  }
  // Re-transmit the same config. applyConfigDoc bumps configId; that's fine —
  // it records a fresh transmission event the bridge can observe.
  String err;
  if (!applyConfigDoc(doc, err)) {
    server.send(500, "application/json",
                String("{\"ok\":false,\"error\":\"") + err + "\"}");
    return;
  }
  server.send(200, "application/json",
              String("{\"ok\":true,\"configId\":") + configId +
              ",\"verified\":" + (lastTxVerified ? "true" : "false") +
              ",\"attempts\":" + lastTxAttempts + "}");
}

// Minimal, unauthed status page for eyeballing a unit in a browser.
void handleRoot() {
  String html = "<!DOCTYPE html><html><head>";
  html += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">";
  html += "<style>body{font-family:sans-serif;padding:20px;background:#f4f4f9;}"
          "code{background:#eee;padding:2px 6px;border-radius:4px;}</style>";
  html += "</head><body>";
  html += "<h1>AC Controller</h1>";
  html += "<p><b>ID:</b> " + String(kDeviceId) + " <i>(from chip MAC " + String(kMacHex) + ")</i></p>";
  html += "<p><b>Location:</b> " + String(kLocation) + "</p>";
  html += "<p><b>Firmware:</b> " FIRMWARE_VERSION "</p>";
  html += "<p><b>Config #:</b> " + String(configId) +
          " (" + (hasAppliedConfig ? "applied this boot" : "inert since boot") + ")</p>";
  html += "<p><b>IR receiver:</b> " +
          String(irReceiverPresent ? "present — transmits are verified"
                                   : "none — transmits are unverified") + "</p>";
  html += "<p>This unit is controlled by the desktop bridge over an "
          "authenticated JSON API. See <code>GET /health</code>.</p>";
  html += "</body></html>";
  server.send(200, "text/html", html);
}

// ---------------------------------------------------------------------------
// Connectivity diagnostic. Prints this unit's network context and, if the bridge
// address has been learned yet, a raw TCP-connect test to it — timings tell a
// refusal (fast RST) apart from a dropped packet (slow timeout). At boot the
// address is usually not learned yet; that's expected (it arrives with the first
// authenticated poll), and register/push each log their own target + result.
// ---------------------------------------------------------------------------
void probeBridge() {
  Serial.print  ("[probe] localIP="); Serial.print(WiFi.localIP());
  Serial.print  (" gateway=");        Serial.print(WiFi.gatewayIP());
  Serial.print  (" dns=");            Serial.println(WiFi.dnsIP());

  if (bridgeBaseUrl.length() == 0) {
    Serial.println("[probe] bridge address: not learned yet (awaiting first authenticated poll)");
    return;
  }
  Serial.printf("[probe] bridge address = \"%s\"\n", bridgeBaseUrl.c_str());

  // Parse host + port out of "http://<host>:<port>".
  String hostport = bridgeBaseUrl;
  int scheme = hostport.indexOf("://");
  if (scheme >= 0) hostport = hostport.substring(scheme + 3);
  String host = hostport;
  uint16_t port = kDefaultBridgePort;
  int colon = hostport.indexOf(':');
  if (colon >= 0) {
    host = hostport.substring(0, colon);
    port = (uint16_t)hostport.substring(colon + 1).toInt();
  }

  IPAddress ip;
  if (!WiFi.hostByName(host.c_str(), ip)) {
    Serial.printf("[probe] could not parse/resolve host '%s'\n", host.c_str());
    return;
  }
  WiFiClient client;
  unsigned long t0 = millis();
  if (client.connect(ip, port)) {
    Serial.printf("[probe] TCP connect OK to %s:%u in %lums\n",
                  ip.toString().c_str(), port, millis() - t0);
    client.stop();
  } else {
    Serial.printf("[probe] TCP connect FAILED to %s:%u after %lums\n",
                  ip.toString().c_str(), port, millis() - t0);
  }
}

// ---------------------------------------------------------------------------
// Self-registration with the desktop bridge (best-effort, non-blocking-ish).
// ---------------------------------------------------------------------------
void registerWithBridge() {
  if (bridgeBaseUrl.length() == 0) return; // address not learned yet
  if (WiFi.status() != WL_CONNECTED) return;

  JsonDocument doc;
  doc["id"]       = kDeviceId;
  doc["mac"]      = kMacHex;
  doc["location"] = kLocation;
  doc["ip"]       = WiFi.localIP().toString();
  doc["firmware"] = FIRMWARE_VERSION;
  doc["schema"]   = CONFIG_SCHEMA_VERSION;
  doc["configId"] = configId;
  // Only sent while this unit still remembers its pre-MAC id; the bridge uses
  // it once to migrate the old entry, then it is inert.
  if (kLegacyDeviceId != nullptr && strcmp(kLegacyDeviceId, kDeviceId) != 0) {
    doc["legacyId"] = kLegacyDeviceId;
  }

  String payload;
  serializeJson(doc, payload);

  HTTPClient http;
  String url = bridgeBaseUrl + "/register";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + kToken);
  int code = http.POST(payload);
  if (code > 0) {
    Serial.printf("Registered with bridge (%d).\n", code);
  } else {
    Serial.printf("Bridge registration failed (%s): %s\n",
                  url.c_str(), http.errorToString(code).c_str());
  }
  http.end();
}

// ---------------------------------------------------------------------------
// Observing the AC's original remote
//
// When someone uses the physical remote, the AC changes state without the bridge
// knowing. We capture that IR frame, decode it, and record it as this unit's
// reported config (same store as a bridge push, but WITHOUT re-transmitting —
// the AC already obeyed its own remote). The bridge learns it on the next GET
// /config reconcile poll; the UI then shows the real state and an "out of sync"
// badge if it differs from the last commanded config. So there is intentionally
// no new bridge/UI endpoint: this rides the existing reported-config path.
// ---------------------------------------------------------------------------

// Map decoded library constants back to the schema-v1 string vocabulary that the
// transmit path (and the bridge validator) already speak.
String modeToStr(uint8_t m) {
  switch (m) {
    case kMitsubishiAcAuto: return "auto";
    case kMitsubishiAcCool: return "cool";
    case kMitsubishiAcHeat: return "heat";
    case kMitsubishiAcDry:  return "dry";
    case kMitsubishiAcFan:  return "fan"; // fan-only; a valid Mode in the UI type
    default:                return "cool";
  }
}

String fanToStr(uint8_t f) {
  if (f == kMitsubishiAcFanAuto)   return "auto";
  if (f == kMitsubishiAcFanSilent) return "silent";
  if (f >= 1 && f <= 4)            return String(f);
  return "auto";
}

// Vertical vane: mirrors parseVaneVert() (auto=0, 1..5, swing=7).
String vaneVertToStr(uint8_t v) {
  if (v == kMitsubishiAcVaneAuto)  return "auto";
  if (v == kMitsubishiAcVaneSwing) return "swing";
  if (v >= 1 && v <= 5)            return String(v);
  return "auto";
}

// Horizontal wide vane: mirrors parseVaneHoriz()'s numbering.
String wideVaneToStr(uint8_t v) {
  switch (v) {
    case kMitsubishiAcWideVaneLeftMax:  return "left";
    case kMitsubishiAcWideVaneLeft:     return "mleft";
    case kMitsubishiAcWideVaneMiddle:   return "middle";
    case kMitsubishiAcWideVaneRight:    return "mright";
    case kMitsubishiAcWideVaneRightMax: return "right";
    case kMitsubishiAcWideVaneWide:     return "wide";
    case kMitsubishiAcWideVaneAuto:     return "auto";
    default:                            return "auto";
  }
}

// Push an observed config straight to the bridge's POST /observed. This is the
// low-latency path: the UI reflects a remote press within one round-trip instead
// of waiting for the bridge's (now gentle) reconcile poll. Best-effort — if it
// fails (or the bridge address isn't learned yet), the periodic GET /config
// reconcile is the backstop.
void pushObserved(const String& configJson) {
  if (bridgeBaseUrl.length() == 0) return; // address not learned yet
  if (WiFi.status() != WL_CONNECTED) return;

  // Body: { "id", "configId", "config": <configJson> }. configJson is already
  // serialized, so splice it in rather than re-parsing it into a JsonDocument.
  String payload = String("{\"id\":\"") + kDeviceId + "\",\"configId\":" + configId +
                   ",\"config\":" + configJson + "}";

  HTTPClient http;
  String url = bridgeBaseUrl + "/observed";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + kToken);
  int code = http.POST(payload);
  if (code > 0) {
    Serial.printf("Pushed observed config to bridge (%d).\n", code);
  } else {
    // Include link state so a push failure can be correlated with WiFi health
    // (e.g. failing while RSSI is very low, or status != connected).
    Serial.printf("Observed push failed (%s): %s [wifiStatus=%d RSSI=%d dBm]\n",
                  url.c_str(), http.errorToString(code).c_str(),
                  WiFi.status(), WiFi.RSSI());
  }
  http.end();
}

// Decode the just-captured frame (in irResults) into a schema-v1 config and
// record it as the reported state. Bumps configId so the bridge sees a fresh
// transmission event and flags drift; does NOT transmit.
void recordObservedFromRemote() {
  acDecoder.setRaw(irResults.state);

  JsonDocument doc;
  doc["schema"]    = CONFIG_SCHEMA_VERSION;
  doc["power"]     = acDecoder.getPower() ? "on" : "off";
  doc["mode"]      = modeToStr(acDecoder.getMode());
  doc["temp"]      = (int)lround(acDecoder.getTemp());
  doc["fan"]       = fanToStr(acDecoder.getFan());
  doc["vaneVert"]  = vaneVertToStr(acDecoder.getVane());
  doc["vaneHoriz"] = wideVaneToStr(acDecoder.getWideVane());

  String canonical;
  serializeJson(doc, canonical);

  lastConfigJson   = canonical;
  hasAppliedConfig = true;
  configId++;
  prefs.putString("lastConfig", lastConfigJson);
  prefs.putUInt("configId", configId);

  Serial.printf("Observed remote command #%u: %s\n", configId, lastConfigJson.c_str());

  // Relay to the bridge immediately so the UI updates within a round-trip.
  pushObserved(canonical);
}

// ---------------------------------------------------------------------------
// WiFi diagnostics. These distinguish the three look-alike failure modes:
//   - power brownout  -> boot reset reason is ESP_RST_BROWNOUT
//   - weak/congested  -> low RSSI at GOT_IP, slow associate
//   - AP deauth/steer -> STA_DISCONNECTED with a reason code (e.g. 15 = 4-way
//                        handshake timeout, 2 = auth expire, 8 = assoc leave)
// ---------------------------------------------------------------------------
const char* resetReasonStr(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_EXT:      return "external";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic/exception";
    case ESP_RST_INT_WDT:  return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT:      return "other watchdog";
    case ESP_RST_DEEPSLEEP:return "deep-sleep wake";
    case ESP_RST_BROWNOUT: return "BROWNOUT (power!)";
    case ESP_RST_SDIO:     return "sdio";
    default:               return "unknown";
  }
}

void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  switch (event) {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      Serial.println("[wifi] associated to AP");
      break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.printf("[wifi] got IP %s  RSSI %d dBm  ch %d\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      // reason codes: https://docs.espressif.com wifi_err_reason_t
      Serial.printf("[wifi] DISCONNECTED reason=%d\n",
                    info.wifi_sta_disconnected.reason);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Setup / loop
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  // Wait briefly for a USB serial host, but DON'T block forever. On the
  // ESP32-S3's native USB, Serial stays false when powered from a wall adapter
  // (no USB host), which would otherwise hang setup() here.
  for (uint8_t i = 0; i < 20 && !Serial; i++) {
    delay(50); // up to ~1s, then continue with or without a host
  }

  // Identity first: everything that follows — boot logs, mDNS, registration —
  // reports this unit's id, so derive it from the chip before any of it runs.
  initDeviceIdentity();
  Serial.printf("[boot] device id: %s  (chip MAC %s)  location: %s\n",
                kDeviceId, kMacHex, kLocation);
  if (kLegacyDeviceId != nullptr && strcmp(kLegacyDeviceId, kDeviceId) != 0) {
    Serial.printf("[boot] reporting legacyId \"%s\" so the bridge can migrate this unit's "
                  "config and schedules onto its chip-derived id\n", kLegacyDeviceId);
  }

  // Why did we (re)boot? A BROWNOUT here points at the power supply/cable, the
  // #1 cause of intermittent WiFi flakiness that clears after a few restarts.
  Serial.printf("[boot] reset reason: %s\n", resetReasonStr(esp_reset_reason()));

  pinMode(kStatusLedPin, OUTPUT);
  digitalWrite(kStatusLedPin, kStatusLedActiveLow ? HIGH : LOW); // off

  // No ac.begin() on purpose — `ac` only builds frames. The IR LED belongs to
  // the RMT transmitter, and begin()'ing IRsend on it would reclaim the GPIO.
  if (!irTx.begin()) {
    Serial.println("[irtx] FATAL: RMT transmitter unavailable; IR sends will fail.");
  }

  // Load persisted state (for read-back only — we do NOT auto-transmit).
  prefs.begin("acctrl", false);
  lastConfigJson = prefs.getString("lastConfig", "");
  configId       = prefs.getUInt("configId", 0);
  // hasAppliedConfig stays false: nothing has been transmitted THIS boot.

  // Connect to WiFi.
  WiFi.onEvent(onWiFiEvent);        // log associate / got-IP / disconnect(reason)
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);      // recover from transient drops without a reboot
  // Disable WiFi modem power-save. By default the ESP32 parks its radio between
  // AP beacons, which adds intermittent multi-second latency spikes to inbound
  // HTTP — the bridge's reconcile polls would occasionally stall for seconds.
  // This unit is mains-powered, so keep the radio always-on for snappy, reliable
  // responses. (Note: this raises average current; if the supply is marginal it
  // can trigger brownouts — watch the boot reset reason above.)
  WiFi.setSleep(false);
  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    // Don't hang forever on a flaky associate: after 20s, kick a fresh attempt
    // so a bad DHCP/handshake round can't wedge boot indefinitely.
    if (millis() - wifiStart > 20000) {
      Serial.println("\n[wifi] not connected after 20s — retrying begin()");
      WiFi.disconnect(true);
      delay(200);
      WiFi.begin(ssid, password);
      wifiStart = millis();
    }
  }
  Serial.printf("\nWiFi connected in %lums. IP %s  RSSI %d dBm  ch %d\n",
                millis() - wifiStart, WiFi.localIP().toString().c_str(),
                WiFi.RSSI(), WiFi.channel());

  // mDNS: hostname http://ac-<location>.local/ AND a browsable service so the
  // bridge can discover every unit with a single _acctrl._tcp query. The
  // hostname stays human-readable (and unchanged by the move to chip-derived
  // ids); the machine identity travels in the id/mac TXT records.
  if (MDNS.begin(kHostname)) {
    MDNS.addService("acctrl", "tcp", 80);
    MDNS.addServiceTxt("acctrl", "tcp", "id", (const char*)kDeviceId);
    MDNS.addServiceTxt("acctrl", "tcp", "mac", (const char*)kMacHex);
    MDNS.addServiceTxt("acctrl", "tcp", "loc", kLocation);
    MDNS.addServiceTxt("acctrl", "tcp", "fw", FIRMWARE_VERSION);
    Serial.printf("mDNS started: http://%s.local/  (service _acctrl._tcp)\n", kHostname);
  } else {
    Serial.println("Error setting up mDNS responder!");
  }

  // Routes.
  server.on("/",         HTTP_GET,  handleRoot);
  server.on("/health",   HTTP_GET,  handleHealth);
  server.on("/config",   HTTP_POST, handleConfigPost);
  server.on("/config",   HTTP_GET,  handleConfigGet);
  server.on("/identify", HTTP_POST, handleIdentify);
  server.on("/resend",   HTTP_POST, handleResend);

  // Collect Authorization (for isAuthorized) and X-Bridge-Port (so an
  // authenticated request can teach us the bridge's listening port).
  const char* headerKeys[] = {"Authorization", "X-Bridge-Port"};
  server.collectHeaders(headerKeys, 2);

  server.begin();
  Serial.println("HTTP server started.");

  // Is there a receiver to listen with? Probe before enableIRIn() takes the pin.
  irReceiverPresent = (kIrReceiverMode == kIrReceiverAuto)
                        ? probeIrReceiver()
                        : (kIrReceiverMode == kIrReceiverPresent);
  if (irReceiverPresent) {
    // Start listening for the AC's original remote.
    irrecv.enableIRIn();
    Serial.printf("IR receiver listening on GPIO %d%s\n", kIrRecvPin,
                  kIrReceiverMode == kIrReceiverAuto ? " (detected)" : " (forced on)");
  } else {
    // Hold the unused input low rather than attaching an interrupt to a
    // floating pin (the probe already left it pulled down; repeated here so a
    // board forced to ABSENT, which skips the probe, is defined too). Transmit
    // verification and remote-watching are both off; sends are a single burst,
    // which is what the physical remote does anyway.
    pinMode(kIrRecvPin, INPUT_PULLDOWN);
    Serial.printf("No IR receiver on GPIO %d%s — transmit verification and "
                  "remote-watching are disabled.\n", kIrRecvPin,
                  kIrReceiverMode == kIrReceiverAuto ? " (probed)" : " (forced off)");
  }

  probeBridge();          // one-shot connectivity diagnostic on boot
  registerWithBridge();
  lastHeartbeatMs = millis();
}

void loop() {
  server.handleClient();

  // Capture commands from the AC's own remote so the bridge/UI learn the real
  // machine state. Only Mitsubishi AC frames are meaningful; ignore stray IR.
  if (irrecv.decode(&irResults)) {
    // Anything decoding here proves a receiver is wired up, whatever the boot
    // probe concluded — a stray frame from an unrelated remote counts. Re-arm
    // verification if a silent run had switched it off, so a receiver that was
    // merely quiet for a while is never written off for good.
    irEverCaptured = true;
    if (!irReceiverPresent && kIrReceiverMode == kIrReceiverAuto) {
      irReceiverPresent = true;
      irSilentBursts = 0;
      Serial.println("[irtx] receiver proved itself — transmit verification back on.");
    }
    // A capture landing right after our own burst is an echo of that burst, not
    // a human at the remote. Verification normally consumes it; this guard covers
    // a later frame in the burst arriving after we stopped looking.
    if (millis() - lastTxEndMs < kIrSelfEchoGuardMs) {
      Serial.println("Ignoring IR capture inside the post-transmit guard window.");
    } else if (irResults.decode_type == decode_type_t::MITSUBISHI_AC) {
      Serial.println("Captured Mitsubishi AC command from the remote.");
      recordObservedFromRemote();
    } else {
      Serial.printf("Ignoring non-Mitsubishi IR: %s\n",
                    typeToString(irResults.decode_type).c_str());
    }
    irrecv.resume();
  }

  // Periodic heartbeat / re-registration (survives DHCP IP changes and lets
  // the bridge detect reboots).
  if (millis() - lastHeartbeatMs >= kHeartbeatIntervalMs) {
    lastHeartbeatMs = millis();
    registerWithBridge();
  }

  delay(2); // yield to keep the ESP32 WiFi stack happy
}
