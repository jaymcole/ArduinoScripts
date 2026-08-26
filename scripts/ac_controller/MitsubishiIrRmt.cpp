#include "MitsubishiIrRmt.h"

// Wire timings, in microseconds. These mirror IRremoteESP8266's ir_Mitsubishi.cpp
// exactly -- the encoding is unchanged, only the thing generating the edges is.
// Keep them in sync if the library's constants ever change.
static const uint16_t kHdrMark = 3400;
static const uint16_t kHdrSpace = 1750;
static const uint16_t kBitMark = 450;
static const uint16_t kOneSpace = 1300;
static const uint16_t kZeroSpace = 420;
static const uint16_t kRptMark = 440;
static const uint16_t kRptSpace = 15500;

static const uint32_t kCarrierHz = 38000;
static const float kCarrierDuty = 0.5f;  // 0.0-1.0, NOT a 0-100 percentage.

// 1MHz tick => 1us per unit. rmt_data_t's duration fields are 15 bits, so the
// longest element we emit (the 15500us repeat gap) fits with room to spare.
static const uint32_t kRmtResolutionHz = 1000000;

bool MitsubishiIrRmt::begin() {
  if (!rmtInit(_pin, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, kRmtResolutionHz)) {
    Serial.printf("[irtx] rmtInit failed on pin %u\n", _pin);
    _ready = false;
    return false;
  }
  // Modulate the HIGH level: a mark is level 1, matching IRsend's default
  // non-inverted drive (mark == LED on). The line idles LOW between frames and
  // after the last symbol, so the LED is dark at rest.
  if (!rmtSetCarrier(_pin, true, true, kCarrierHz, kCarrierDuty)) {
    Serial.printf("[irtx] rmtSetCarrier failed on pin %u\n", _pin);
    _ready = false;
    return false;
  }
  _ready = true;
  Serial.printf("[irtx] RMT transmitter ready on pin %u (%luHz carrier)\n",
                _pin, (unsigned long)kCarrierHz);
  return true;
}

size_t MitsubishiIrRmt::buildFrames(const uint8_t* state, uint8_t frames) {
  size_t n = 0;
  uint32_t total = 0;

  // Write one symbol as a mark/space pair and accumulate the expected duration.
  auto put = [&](uint16_t mark, uint16_t space) {
    _symbols[n].level0 = 1;
    _symbols[n].duration0 = mark;
    _symbols[n].level1 = 0;
    _symbols[n].duration1 = space;
    total += (uint32_t)mark + (uint32_t)space;
    n++;
  };

  for (uint8_t f = 0; f < frames; f++) {
    put(kHdrMark, kHdrSpace);
    for (uint16_t byteIdx = 0; byteIdx < kStateLength; byteIdx++) {
      // Mitsubishi AC is sent LSB-first within each byte (sendGeneric is called
      // with MSBfirst == false).
      for (uint8_t bit = 0; bit < 8; bit++) {
        const bool one = state[byteIdx] & (1 << bit);
        put(kBitMark, one ? kOneSpace : kZeroSpace);
      }
    }
    // Footer doubles as the inter-frame gap. Emitting it after the final frame
    // too is what the library does, and it conveniently guarantees ~15.5ms of
    // silence after the burst -- long enough for the IR receiver's 15ms capture
    // timeout to close, so the caller can immediately read back what we sent.
    put(kRptMark, kRptSpace);
  }

  _lastExpectedUs = total;
  return n;
}

bool MitsubishiIrRmt::send(const uint8_t* state, uint16_t repeats) {
  if (!_ready || state == nullptr) return false;

  uint8_t frames = (uint8_t)min((uint32_t)repeats + 1, (uint32_t)kMaxFrames);
  const size_t symbols = buildFrames(state, frames);

  // Generous ceiling: we only want rmtWrite to give up if the peripheral has
  // genuinely wedged, never because the burst is legitimately long.
  const uint32_t timeoutMs = (_lastExpectedUs / 1000UL) + 250UL;

  const uint32_t t0 = micros();
  const bool ok = rmtWrite(_pin, _symbols, symbols, timeoutMs);
  _lastDurationUs = micros() - t0;

  if (!ok) {
    Serial.printf("[irtx] rmtWrite FAILED (%u frames, %u symbols, %lums timeout)\n",
                  frames, (unsigned)symbols, (unsigned long)timeoutMs);
  }
  return ok;
}
