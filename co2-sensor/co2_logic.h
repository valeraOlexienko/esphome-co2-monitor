// co2_logic.h — pure, hardware-free logic shared by the firmware lambdas in
// co2-sensor.yaml and the host unit tests in tests/.
// Keep this file free of ESPHome / ESP-IDF / Arduino calls so it compiles on
// any C++17 compiler.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace co2logic {

// ============================================================================
// Battery
// ============================================================================

// Single-cell Li-ion open-circuit voltage curve.
// 3.40 V is "empty" on the TTGO T5: below that the RT9080 3.3 V regulator
// drops out and the board's sleep current rises ~30x, so the last tenths of
// a volt are not usable capacity.
static const float BATT_V[] = {4.20f, 4.10f, 4.00f, 3.92f, 3.87f, 3.82f, 3.78f,
                               3.74f, 3.70f, 3.65f, 3.55f, 3.45f, 3.40f};
static const int   BATT_P[] = {100,   92,    82,    70,    60,    50,    40,
                               30,    20,    12,    5,     2,     0};
static const int   BATT_N = 13;
static const float BATT_EMPTY_V = 3.40f;

// Voltage -> percent, linear between table points, clamped to [0, 100].
inline int battery_percent_from_voltage(float v) {
  if (v >= BATT_V[0]) return 100;
  if (v <= BATT_V[BATT_N - 1]) return 0;
  for (int i = 0; i < BATT_N - 1; i++) {
    if (v >= BATT_V[i + 1]) {
      float ratio = (v - BATT_V[i + 1]) / (BATT_V[i] - BATT_V[i + 1]);
      return BATT_P[i + 1] + (int) (ratio * (BATT_P[i] - BATT_P[i + 1]) + 0.5f);
    }
  }
  return 0;
}

// Smooth the displayed percentage across wakes while on battery, using the
// previous value kept in RTC memory (no flash writes):
//  - on USB, or with no previous value (cold boot): show the raw value
//  - small differences (<= 2 points) pass through unchanged
//  - larger jumps move a quarter of the way, at least one point, so the
//    display always converges and a single noisy sample cannot swing it.
inline int battery_percent_smoothed(int prev_pct, int raw_pct, bool on_usb) {
  if (on_usb || prev_pct <= 0) return raw_pct;
  int diff = raw_pct - prev_pct;
  if (diff >= -2 && diff <= 2) return raw_pct;
  int step = diff > 0 ? (diff + 3) / 4 : -((-diff + 3) / 4);
  return prev_pct + step;
}

// USB presence from repeated reads of GPIO3 (U0RXD) with the ESP32 pull-down
// (~45 kOhm) on. The bus-powered CP2104 USB bridge drives that line HIGH
// against it only once a computer has enumerated it; otherwise it reads LOW.
// Majority of samples decides. A wall charger reads like battery: the CP2104
// stays in USB suspend and the line stays low. Reading the line ~20 us after
// releasing the pull-down is no way round that: on the device it read 5/5 high
// on battery too (2026-11-30, cause not identified), so it cannot be used.
inline bool usb_present_from_samples(int high_count, int total) {
  return total > 0 && high_count * 2 > total;
}

// While awake, GPIO3 is polled between measurements so plugging or unplugging
// a computer shows within seconds instead of at the next interval. A change
// only triggers the normal measurement: the battery read stays the one place
// that sets the USB flags, and the CO2 chain the one way into deep sleep.
// It triggers when
//  - USB_POLL_CONFIRM polls in a row disagree with the flag (no single glitch),
//  - no measurement chain may still be running (USB_POLL_BUSY_S after the last
//    trigger covers the 5 s SCD41 read, the e-paper BUSY waits and 5 s on air),
//  - it has not already triggered for this level: if the battery read then
//    disagrees with the poll, the two cannot ping-pong a measurement every
//    window; the next agreement re-arms it.
static const int USB_POLL_CONFIRM = 2;
static const uint32_t USB_POLL_BUSY_S = 20;
struct UsbPoll {
  int streak;   // polls in a row that disagree with the flag
  int pending;  // level a measurement was triggered for, -1 = none
};
inline bool usb_poll_triggers(UsbPoll &p, bool polled, bool flag, uint32_t now_s,
                              uint32_t last_trigger_s) {
  if (polled == flag) {
    p.streak = 0;
    p.pending = -1;
    return false;
  }
  if (p.streak < USB_POLL_CONFIRM) p.streak++;
  if (p.streak < USB_POLL_CONFIRM) return false;
  if (p.pending == (int) polled) return false;
  if (now_s - last_trigger_s < USB_POLL_BUSY_S) return false;
  p.pending = (int) polled;
  return true;
}

// True when the cell is below the usable floor and nothing is charging it.
// Requires a real reading (v > 0.5 V) so a cold boot without one is never
// treated as critical.
inline bool battery_critical(float v, bool on_usb) {
  return !on_usb && v > 0.5f && v < BATT_EMPTY_V;
}

// Deep-sleep length: the configured interval, or one hour when the battery is
// critical to stretch what is left.
static const uint32_t CRITICAL_SLEEP_SECS = 3600;
inline uint32_t sleep_secs(int interval_secs, bool critical) {
  return critical ? CRITICAL_SLEEP_SECS : (uint32_t) interval_secs;
}

// ============================================================================
// Timing
// ============================================================================

// Seconds between two readings, used as the graph step.
// Falls back to the configured interval after a cold boot (last == 0) or a
// clock jump (SNTP sync moves the clock by years), caps at 2x the interval so
// a glitch cannot eat the whole 1 h window, and is never below 1.
inline uint16_t graph_step_secs(int64_t now_s, int64_t last_s, int interval_s, bool *capped) {
  int64_t gap = now_s - last_s;
  int64_t elapsed = (last_s > 0 && gap > 0 && gap < 86400) ? gap : interval_s;
  if (elapsed < 1) elapsed = 1;
  int64_t max_step = (int64_t) interval_s * 2;
  bool c = elapsed > max_step;
  if (c) elapsed = max_step;
  if (capped) *capped = c;
  return (uint16_t) elapsed;
}

// WiFi-ON scheduling: a measurement is due once the interval has passed since
// the last *trigger* (not since the data arrived ~5 s later, which made every
// cycle one tick late).
inline bool measurement_due(uint32_t now_s, uint32_t last_trigger_s, int interval_s) {
  if (last_trigger_s == 0) return false;
  return (now_s - last_trigger_s) >= (uint32_t) interval_s;
}

// Button wake from deep sleep: hold at least this long to switch WiFi on,
// anything shorter switches the layout.
static const int WAKE_HOLD_WIFI_MS = 1500;
inline bool wake_hold_enables_wifi(int hold_ms) { return hold_ms >= WAKE_HOLD_WIFI_MS; }

// Long press cycles the measurement interval.
static const int INTERVALS[] = {60, 120, 300, 600};
static const int INTERVAL_COUNT = 4;
inline int next_interval_idx(int idx) {
  if (idx < 0 || idx >= INTERVAL_COUNT) return 0;
  return (idx + 1) % INTERVAL_COUNT;
}
inline int interval_secs_for_idx(int idx) {
  return (idx >= 0 && idx < INTERVAL_COUNT) ? INTERVALS[idx] : INTERVALS[0];
}
inline const char *interval_label(int secs) {
  return secs == 60 ? "1m" : (secs == 120 ? "2m" : (secs == 300 ? "5m" : "10m"));
}

// ============================================================================
// Display
// ============================================================================

inline const char *co2_status_label(float co2) {
  return co2 < 800 ? "GOOD" : (co2 < 1200 ? "OK" : "HIGH!");
}

// Graph geometry. x: right edge (gw) is "now", a point `age_s` seconds old is
// further left; negative means older than the window. y: ppm clamped to the
// axis range, top of the graph is co2_max.
inline int graph_x_for_age(long age_s, int gw, int window_s) {
  return gw - (int) (age_s * gw / window_s);
}
inline int graph_y_for_ppm(int ppm, int gt, int gb, int co2_min, int co2_max) {
  if (ppm < co2_min) ppm = co2_min;
  if (ppm > co2_max) ppm = co2_max;
  return gb - (ppm - co2_min) * (gb - gt) / (co2_max - co2_min);
}

// Reference line on the chart: the widely used 1000 ppm indoor limit. It is a
// multiple of every grid step up to 1000, so on any chart narrower than
// ~4000 ppm it sits on a labelled grid line.
static const int CO2_NORM_PPM = 1000;

// Chart y-axis fitted to the readings shown (auto-zoom). The range covers the
// data plus 10% headroom and spans at least GRAPH_MIN_SPAN ppm, so sensor
// noise (~10 ppm) does not look like a swing; flat data sits in the middle.
// Both ends snap to a grid step chosen so there are at most GRAPH_MAX_BANDS
// bands, which keeps the 12 px scale labels apart on the 59 px chart.
// min_ppm > max_ppm means no readings and gives a range around 400..1000.
static const int GRAPH_MIN_SPAN = 300;
static const int GRAPH_MAX_BANDS = 4;
struct GraphRange {
  int lo;
  int hi;
  int step;
};
inline GraphRange graph_auto_range(int min_ppm, int max_ppm) {
  if (min_ppm > max_ppm) {
    min_ppm = 400;
    max_ppm = CO2_NORM_PPM;
  }
  int span = max_ppm - min_ppm;
  int pad = (span < GRAPH_MIN_SPAN ? GRAPH_MIN_SPAN : span) / 10;
  int lo = min_ppm - pad, hi = max_ppm + pad;
  int extra = GRAPH_MIN_SPAN - (hi - lo);
  if (extra > 0) {
    lo -= extra / 2;
    hi += extra - extra / 2;
  }
  if (lo < 0) {
    hi -= lo;
    lo = 0;
  }
  static const int STEPS[] = {50, 100, 200, 250, 500, 1000, 2000, 5000, 10000, 20000};
  GraphRange r = {0, 0, 0};
  for (int s : STEPS) {
    r.step = s;
    r.lo = lo / s * s;
    r.hi = (hi + s - 1) / s * s;
    if ((r.hi - r.lo) / s <= GRAPH_MAX_BANDS) break;
  }
  return r;
}

// The oldest point inside the window rarely sits on the left edge: in deep
// sleep each cycle is the interval plus ~14 s awake, so at 10 min the 6th
// point back is ~51 min old and the 7th is just outside. The line towards
// that older point is still drawn, cut at x = 0; stopping at the last point
// inside left the left part of a full chart blank, as if it had restarted.
// Returns the y where the segment from (x_old, y_old), x_old < 0, to
// (x_new, y_new), x_new >= 0, crosses x = 0, rounded to the nearest pixel.
inline int graph_y_at_left_edge(int x_old, int y_old, int x_new, int y_new) {
  int den = x_new - x_old;
  if (den <= 0) return y_new;
  int num = (y_old - y_new) * x_new;
  int q = num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
  return y_new + q;
}

// Battery icon: width of the black fill inside an icon whose inner area is
// `inner_w` pixels wide.
inline int battery_fill_width(int pct, int inner_w) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return (int) ((float) inner_w * pct / 100.0f);
}

// Charging bolt glyph, 6 px wide x 9 px tall; one byte per row, bit n = column n.
//   ...##.
//   ..##..
//   .##...
//   #####.
//   .#####
//   ...##.
//   ..##..
//   .##...
//   .#....
static const int BOLT_W = 6;
static const int BOLT_H = 9;
static const uint8_t BOLT_ROWS[BOLT_H] = {0x18, 0x0C, 0x06, 0x1F, 0x3E, 0x18, 0x0C, 0x06, 0x02};

inline bool bolt_has_pixel(int col, int row) {
  if (col < 0 || col >= BOLT_W || row < 0 || row >= BOLT_H) return false;
  return (BOLT_ROWS[row] >> col) & 1;
}

// The bolt sits on top of the battery fill, so a single colour vanishes
// wherever it matches the background (black on black between ~59% and ~81%
// with the old drawing). Colour each pixel against what is under it: white
// over the filled part (x < fill_end_x), black over the empty part.
// Returns true when the bolt pixel at screen column x must be drawn black.
inline bool bolt_pixel_black(int x, int fill_end_x) { return x >= fill_end_x; }

// ============================================================================
// BLE / BTHome v2
// ============================================================================

// Builds the BTHome v2 service data, UUID 0xFCD2 first (little-endian), then
// the device-info byte and the measurements in ascending object-id order as
// the spec requires: 0x01 battery, 0x02 temperature, 0x03 humidity, 0x12 CO2.
// Returns the number of bytes the packet needs; never writes past `cap`.
static const size_t BTHOME_MAX_LEN = 2 + 1 + 2 + 3 + 3 + 3;  // 14 bytes

inline size_t bthome_build(uint8_t *out, size_t cap, int battery_pct,
                           bool has_temp, float temp_c,
                           bool has_hum, float hum_pct,
                           bool has_co2, float co2_ppm) {
  size_t n = 0;
  auto put = [&](uint8_t b) {
    if (n < cap) out[n] = b;
    n++;
  };
  put(0xD2); put(0xFC);  // service UUID 0xFCD2
  put(0x40);             // BTHome v2, unencrypted, regular updates
  int b = battery_pct < 0 ? 0 : (battery_pct > 100 ? 100 : battery_pct);
  put(0x01); put((uint8_t) b);
  if (has_temp) {
    float scaled = temp_c * 100.0f;
    int16_t t = (int16_t) (scaled >= 0 ? scaled + 0.5f : scaled - 0.5f);
    put(0x02); put((uint8_t) (t & 0xFF)); put((uint8_t) ((t >> 8) & 0xFF));
  }
  if (has_hum) {
    float scaled = hum_pct * 100.0f;
    if (scaled < 0) scaled = 0;
    uint16_t h = (uint16_t) (scaled + 0.5f);
    put(0x03); put((uint8_t) (h & 0xFF)); put((uint8_t) ((h >> 8) & 0xFF));
  }
  if (has_co2) {
    float scaled = co2_ppm < 0 ? 0 : co2_ppm;
    uint16_t c = (uint16_t) (scaled + 0.5f);
    put(0x12); put((uint8_t) (c & 0xFF)); put((uint8_t) ((c >> 8) & 0xFF));
  }
  return n;
}

}  // namespace co2logic
