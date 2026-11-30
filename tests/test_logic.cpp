// Host unit tests for the pure firmware logic (no hardware, no ESPHome).
// Build and run:  make -C tests test
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#define RTC_DATA_ATTR
#include "../co2-sensor/co2_logic.h"
#include "../co2-sensor/rtc_graph.h"

using namespace co2logic;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                                  \
  do {                                                                               \
    g_checks++;                                                                      \
    if (!(cond)) {                                                                   \
      g_failures++;                                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
    }                                                                                \
  } while (0)

#define CHECK_EQ(actual, expected)                                                   \
  do {                                                                               \
    g_checks++;                                                                      \
    auto a_ = (actual);                                                              \
    auto e_ = (expected);                                                            \
    if (!(a_ == e_)) {                                                               \
      g_failures++;                                                                  \
      std::printf("FAIL %s:%d: %s == %s  (got %lld, want %lld)\n", __FILE__,        \
                  __LINE__, #actual, #expected, (long long) a_, (long long) e_);     \
    }                                                                                \
  } while (0)

#define CHECK_RANGE(actual, lo, hi)                                                  \
  do {                                                                               \
    g_checks++;                                                                      \
    auto a_ = (actual);                                                              \
    if (a_ < (lo) || a_ > (hi)) {                                                    \
      g_failures++;                                                                  \
      std::printf("FAIL %s:%d: %s in [%lld, %lld]  (got %lld)\n", __FILE__,          \
                  __LINE__, #actual, (long long) (lo), (long long) (hi),             \
                  (long long) a_);                                                   \
    }                                                                                \
  } while (0)

// ---------------------------------------------------------------------------
// Battery curve
// ---------------------------------------------------------------------------
static void test_battery_curve() {
  // Endpoints and clamping
  CHECK_EQ(battery_percent_from_voltage(4.30f), 100);
  CHECK_EQ(battery_percent_from_voltage(4.20f), 100);
  CHECK_EQ(battery_percent_from_voltage(3.40f), 0);
  CHECK_EQ(battery_percent_from_voltage(3.30f), 0);
  CHECK_EQ(battery_percent_from_voltage(0.00f), 0);

  // Table points map exactly
  CHECK_EQ(battery_percent_from_voltage(4.10f), 92);
  CHECK_EQ(battery_percent_from_voltage(3.82f), 50);
  CHECK_EQ(battery_percent_from_voltage(3.70f), 20);
  CHECK_EQ(battery_percent_from_voltage(3.55f), 5);

  // Linear interpolation between points
  CHECK_EQ(battery_percent_from_voltage(4.15f), 96);
  CHECK_RANGE(battery_percent_from_voltage(3.60f), 8, 9);

  // The whole point of the new curve: the plateau is not "60-70%", and the
  // knee near the board's regulator floor is single digits, not 20-35%.
  CHECK_RANGE(battery_percent_from_voltage(3.75f), 30, 35);
  CHECK_RANGE(battery_percent_from_voltage(3.50f), 2, 5);
  CHECK_RANGE(battery_percent_from_voltage(3.45f), 1, 3);

  // Monotonic over the whole range
  int prev = -1;
  for (int mv = 3000; mv <= 4300; mv += 5) {
    int p = battery_percent_from_voltage(mv / 1000.0f);
    CHECK(p >= 0 && p <= 100);
    CHECK(p >= prev);
    prev = p;
  }
}

static void test_battery_smoothing() {
  // No previous value (cold boot) and USB: raw passes through
  CHECK_EQ(battery_percent_smoothed(0, 57, false), 57);
  CHECK_EQ(battery_percent_smoothed(40, 100, true), 100);
  CHECK_EQ(battery_percent_smoothed(40, 0, true), 0);

  // Small differences pass through unchanged
  CHECK_EQ(battery_percent_smoothed(40, 38, false), 38);
  CHECK_EQ(battery_percent_smoothed(40, 42, false), 42);
  CHECK_EQ(battery_percent_smoothed(40, 40, false), 40);

  // Larger jumps are damped to a quarter...
  CHECK_EQ(battery_percent_smoothed(40, 20, false), 35);
  CHECK_EQ(battery_percent_smoothed(40, 60, false), 45);
  // ...but always move at least one point toward the raw value
  CHECK_EQ(battery_percent_smoothed(40, 37, false), 39);
  CHECK_EQ(battery_percent_smoothed(40, 43, false), 41);

  // Converges all the way to 0 (so "0%" is reachable) and to 100
  int p = 50;
  for (int i = 0; i < 40 && p != 0; i++) p = battery_percent_smoothed(p, 0, false);
  CHECK_EQ(p, 0);
  p = 50;
  for (int i = 0; i < 40 && p != 100; i++) p = battery_percent_smoothed(p, 100, false);
  CHECK_EQ(p, 100);

  // A single noisy sample cannot swing the display far
  CHECK_RANGE(battery_percent_smoothed(40, 90, false), 41, 55);
}

static void test_usb_and_critical() {
  CHECK(usb_present_from_samples(5, 5));
  CHECK(usb_present_from_samples(3, 5));
  CHECK(!usb_present_from_samples(2, 5));
  CHECK(!usb_present_from_samples(0, 5));
  CHECK(!usb_present_from_samples(0, 0));

  // Plug while awake (flag false): the second disagreeing poll triggers
  UsbPoll p = {0, -1};
  CHECK(!usb_poll_triggers(p, true, false, 100, 50));
  CHECK(usb_poll_triggers(p, true, false, 103, 50));
  // The measurement it started sets the flag; agreement re-arms
  CHECK(!usb_poll_triggers(p, true, true, 106, 103));
  // Unplug soon after: waits out the busy window, then triggers
  CHECK(!usb_poll_triggers(p, false, true, 109, 103));
  CHECK(!usb_poll_triggers(p, false, true, 112, 103));
  CHECK(usb_poll_triggers(p, false, true, 123, 103));
  // A single glitch never triggers
  p = {0, -1};
  CHECK(!usb_poll_triggers(p, true, false, 200, 50));
  CHECK(!usb_poll_triggers(p, false, false, 203, 50));
  CHECK(!usb_poll_triggers(p, true, false, 206, 50));
  CHECK(!usb_poll_triggers(p, false, false, 209, 50));
  // Boot: last trigger 0 and the clock still small, so nothing fires before
  // the boot measurement has had its window
  p = {0, -1};
  CHECK(!usb_poll_triggers(p, true, false, 3, 0));
  CHECK(!usb_poll_triggers(p, true, false, 6, 0));
  // The battery read disagrees with the poll (flag stays false): one trigger,
  // then no measurement every busy window
  p = {0, -1};
  int fired = 0;
  uint32_t last = 50;
  for (uint32_t t = 100; t < 1000; t += 3)
    if (usb_poll_triggers(p, true, false, t, last)) { fired++; last = t; }
  CHECK_EQ(fired, 1);

  CHECK(battery_critical(3.39f, false));
  CHECK(!battery_critical(3.39f, true));    // charging: never critical
  CHECK(!battery_critical(3.40f, false));
  CHECK(!battery_critical(3.41f, false));
  CHECK(!battery_critical(0.00f, false));   // no reading yet: never critical

  CHECK_EQ(sleep_secs(600, false), 600u);
  CHECK_EQ(sleep_secs(60, false), 60u);
  CHECK_EQ(sleep_secs(600, true), 3600u);
}

// ---------------------------------------------------------------------------
// Timing
// ---------------------------------------------------------------------------
static void test_graph_step() {
  bool capped = true;
  // Regular sleep cycle: the real gap
  CHECK_EQ(graph_step_secs(1000, 400, 600, &capped), 600);
  CHECK(!capped);
  // Button wake in the middle of a sleep interval: the real, shorter gap
  CHECK_EQ(graph_step_secs(520, 400, 600, &capped), 120);
  CHECK(!capped);
  // Cold boot (no previous stamp): configured interval
  CHECK_EQ(graph_step_secs(1000, 0, 600, &capped), 600);
  CHECK(!capped);
  // Clock jumped (SNTP sync): configured interval, not a day-long step
  CHECK_EQ(graph_step_secs(1700000000LL, 500, 600, &capped), 600);
  CHECK(!capped);
  // Clock went backwards: configured interval
  CHECK_EQ(graph_step_secs(100, 400, 600, &capped), 600);
  // Glitch: capped at 2x interval and reported
  CHECK_EQ(graph_step_secs(2000, 400, 600, &capped), 1200);
  CHECK(capped);
  // Never below 1 s
  CHECK_EQ(graph_step_secs(401, 400, 600, &capped), 1);
  // Null pointer for capped is allowed
  CHECK_EQ(graph_step_secs(1000, 400, 600, nullptr), 600);
}

static void test_measurement_due() {
  CHECK(!measurement_due(100, 0, 60));          // nothing triggered yet
  CHECK(!measurement_due(62, 3, 60));           // 59 s since trigger
  CHECK(measurement_due(63, 3, 60));            // exactly the interval
  CHECK(measurement_due(900, 3, 600));
  CHECK(!measurement_due(602, 3, 600));
  // millis()/1000 wraps after ~49 days: unsigned arithmetic still works
  CHECK(measurement_due(5, 4294967290u, 10));
  CHECK(!measurement_due(5, 4294967290u, 60));
}

static void test_button_logic() {
  CHECK(!wake_hold_enables_wifi(0));
  CHECK(!wake_hold_enables_wifi(1499));
  CHECK(wake_hold_enables_wifi(1500));
  CHECK(wake_hold_enables_wifi(5000));

  CHECK_EQ(next_interval_idx(0), 1);
  CHECK_EQ(next_interval_idx(1), 2);
  CHECK_EQ(next_interval_idx(2), 3);
  CHECK_EQ(next_interval_idx(3), 0);
  CHECK_EQ(next_interval_idx(7), 0);   // corrupted index recovers
  CHECK_EQ(next_interval_idx(-1), 0);

  CHECK_EQ(interval_secs_for_idx(0), 60);
  CHECK_EQ(interval_secs_for_idx(1), 120);
  CHECK_EQ(interval_secs_for_idx(2), 300);
  CHECK_EQ(interval_secs_for_idx(3), 600);
  CHECK_EQ(interval_secs_for_idx(9), 60);

  CHECK(std::strcmp(interval_label(60), "1m") == 0);
  CHECK(std::strcmp(interval_label(120), "2m") == 0);
  CHECK(std::strcmp(interval_label(300), "5m") == 0);
  CHECK(std::strcmp(interval_label(600), "10m") == 0);
}

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------
static void test_display_helpers() {
  CHECK(std::strcmp(co2_status_label(799.0f), "GOOD") == 0);
  CHECK(std::strcmp(co2_status_label(800.0f), "OK") == 0);
  CHECK(std::strcmp(co2_status_label(1199.0f), "OK") == 0);
  CHECK(std::strcmp(co2_status_label(1200.0f), "HIGH!") == 0);

  const int GW = 249, WINDOW = 3600;
  CHECK_EQ(graph_x_for_age(0, GW, WINDOW), 249);        // now = right edge
  CHECK_EQ(graph_x_for_age(1800, GW, WINDOW), 125);     // half an hour = middle
  CHECK_EQ(graph_x_for_age(3600, GW, WINDOW), 0);       // one hour = left edge
  // Integer pixel math: anything up to ~14 s past the hour still lands on
  // x = 0; clearly older points go negative and the caller only draws the
  // line towards the first of them, cut at x = 0 (test_graph_left_edge)
  CHECK(graph_x_for_age(3614, GW, WINDOW) >= 0);
  CHECK(graph_x_for_age(3700, GW, WINDOW) < 0);
  // 10-minute points fill the window with 6 points, 1-minute points with 60
  CHECK(graph_x_for_age(600 * 5, GW, WINDOW) >= 0);
  CHECK(graph_x_for_age(600 * 6, GW, WINDOW) <= 0);
  CHECK(graph_x_for_age(60 * 59, GW, WINDOW) > 0);

  const int GT = 16, GB = 75, MIN = 390, MAX = 1800;
  CHECK_EQ(graph_y_for_ppm(390, GT, GB, MIN, MAX), 75);   // bottom
  CHECK_EQ(graph_y_for_ppm(1800, GT, GB, MIN, MAX), 16);  // top
  CHECK_EQ(graph_y_for_ppm(100, GT, GB, MIN, MAX), 75);   // clamped low
  CHECK_EQ(graph_y_for_ppm(5000, GT, GB, MIN, MAX), 16);  // clamped high
  CHECK_EQ(graph_y_for_ppm(1095, GT, GB, MIN, MAX), 46);  // midpoint
  // Higher CO2 is never drawn lower on the screen
  int prev_y = 1000;
  for (int ppm = 300; ppm <= 2000; ppm += 10) {
    int y = graph_y_for_ppm(ppm, GT, GB, MIN, MAX);
    CHECK(y <= prev_y);
    CHECK(y >= GT && y <= GB);
    prev_y = y;
  }
}

static void test_graph_auto_range() {
  GraphRange r = graph_auto_range(470, 570);  // good air: zoomed in
  CHECK_EQ(r.lo, 300);
  CHECK_EQ(r.hi, 700);
  CHECK_EQ(r.step, 100);
  r = graph_auto_range(640, 1150);  // stuffy room: the norm is a grid line
  CHECK_EQ(r.lo, 500);
  CHECK_EQ(r.hi, 1250);
  CHECK_EQ(r.step, 250);
  CHECK(r.lo < CO2_NORM_PPM && CO2_NORM_PPM < r.hi);
  CHECK_EQ((CO2_NORM_PPM - r.lo) % r.step, 0);
  r = graph_auto_range(850, 850);  // flat: minimum span
  CHECK_EQ(r.lo, 700);
  CHECK_EQ(r.hi, 1000);
  CHECK_EQ(r.step, 100);
  r = graph_auto_range(420, 2500);  // party: coarse steps, never below 0
  CHECK_EQ(r.lo, 0);
  CHECK_EQ(r.hi, 3000);
  CHECK_EQ(r.step, 1000);
  r = graph_auto_range(1 << 30, 0);  // no readings
  CHECK_EQ(r.lo, 250);
  CHECK_EQ(r.hi, 1250);
  CHECK_EQ(r.step, 250);

  // Flat data sits in the middle
  for (int v : {420, 600, 850, 1234, 2000}) {
    r = graph_auto_range(v, v);
    CHECK_RANGE((v - r.lo) * 100 / (r.hi - r.lo), 40, 60);
  }

  // Any data: covered, at least the minimum span, both ends on the step,
  // 3-4 bands so the scale labels never crowd, never negative
  int bad = 0;
  for (int mn = 0; mn <= 5000; mn += 7)
    for (int mx = mn; mx <= mn + 5000; mx += 13) {
      GraphRange g = graph_auto_range(mn, mx);
      int bands = (g.hi - g.lo) / g.step;
      if (g.lo > mn || g.hi < mx || g.hi - g.lo < GRAPH_MIN_SPAN || g.lo < 0 ||
          g.lo % g.step != 0 || g.hi % g.step != 0 || bands < 3 || bands > GRAPH_MAX_BANDS)
        bad++;
    }
  CHECK_EQ(bad, 0);
}

static void test_graph_left_edge() {
  const int GW = 249, WINDOW = 3600;
  // Regression (photo of a full chart at 10 min in deep sleep): each cycle is
  // the interval plus the time awake, ~614 s, so the 7th point is just outside
  // the window and the line used to stop at the 6th, 37 px from the left edge
  CHECK_EQ(graph_x_for_age(614 * 5, GW, WINDOW), 37);
  CHECK(graph_x_for_age(614 * 6, GW, WINDOW) < 0);

  CHECK_EQ(graph_y_at_left_edge(-5, 30, 37, 30), 30);   // flat line keeps its level
  CHECK_EQ(graph_y_at_left_edge(-10, 20, 10, 40), 30);  // halfway, both directions
  CHECK_EQ(graph_y_at_left_edge(-10, 40, 10, 20), 30);
  CHECK_EQ(graph_y_at_left_edge(-1, 16, 2, 75), 36);    // 35.67 rounds to nearest
  CHECK_EQ(graph_y_at_left_edge(-1, 75, 2, 16), 55);    // 55.33
  CHECK_EQ(graph_y_at_left_edge(-7, 60, 0, 25), 25);    // newer point on the edge
  CHECK_EQ(graph_y_at_left_edge(0, 60, 40, 25), 60);    // older point on the edge
  CHECK_EQ(graph_y_at_left_edge(5, 60, 5, 25), 25);     // degenerate: no division by 0

  // Always between the two points, for every position the window can produce
  // (steps are capped at 2x the interval, so x_old stays above -90)
  int outside = 0;
  for (int x_old = -90; x_old < 0; x_old++)
    for (int x_new = 0; x_new <= GW; x_new += 7)
      for (int y_old = 16; y_old <= 75; y_old += 3)
        for (int y_new = 16; y_new <= 75; y_new += 3) {
          int y = graph_y_at_left_edge(x_old, y_old, x_new, y_new);
          int lo = y_old < y_new ? y_old : y_new;
          int hi = y_old < y_new ? y_new : y_old;
          if (y < lo || y > hi) outside++;
        }
  CHECK_EQ(outside, 0);
}

static void test_battery_icon() {
  // Footer battery icon geometry, as drawn in co2-sensor.yaml
  const int bx = 225, by = 100, bw = 24, bh = 11, inner_w = bw - 2;

  CHECK_EQ(battery_fill_width(0, inner_w), 0);
  CHECK_EQ(battery_fill_width(100, inner_w), 22);
  CHECK_EQ(battery_fill_width(61, inner_w), 13);
  CHECK_EQ(battery_fill_width(150, inner_w), 22);   // clamped
  CHECK_EQ(battery_fill_width(-5, inner_w), 0);     // clamped

  // The glyph is a real shape that fits inside the icon's inner area
  int bolt_pixels = 0;
  for (int r = 0; r < BOLT_H; r++)
    for (int c = 0; c < BOLT_W; c++)
      if (bolt_has_pixel(c, r)) bolt_pixels++;
  CHECK(bolt_pixels >= 15);
  CHECK(!bolt_has_pixel(-1, 0));
  CHECK(!bolt_has_pixel(BOLT_W, 0));
  CHECK(!bolt_has_pixel(0, BOLT_H));
  const int lx = bx + bw / 2 - 3, ly = by + 1;
  CHECK(lx >= bx + 1 && lx + BOLT_W - 1 <= bx + bw - 2);
  CHECK(ly >= by + 1 && ly + BOLT_H - 1 <= by + bh - 2);

  // Regression: the old single-colour bolt was black on black between ~59%
  // and ~81%. Every bolt pixel must contrast with the pixel under it at every
  // charge level. The background is derived here from the fill rectangle
  // (x from bx+1 to bx+fill_w inclusive), independently of the helper.
  for (int pct = 0; pct <= 100; pct++) {
    int fill_w = battery_fill_width(pct, inner_w);
    int fill_end = bx + 1 + fill_w;
    int invisible = 0;
    for (int r = 0; r < BOLT_H; r++) {
      for (int c = 0; c < BOLT_W; c++) {
        if (!bolt_has_pixel(c, r)) continue;
        int x = lx + c;
        bool background_black = x >= bx + 1 && x <= bx + fill_w;
        if (bolt_pixel_black(x, fill_end) == background_black) invisible++;
      }
    }
    CHECK_EQ(invisible, 0);
  }
}

// ---------------------------------------------------------------------------
// BTHome v2 packet
// ---------------------------------------------------------------------------
static void test_bthome() {
  uint8_t buf[32];
  std::memset(buf, 0xAA, sizeof(buf));
  size_t n = bthome_build(buf, sizeof(buf), 87, true, 22.819976f, true, 51.924133f, true, 1221.0f);
  CHECK_EQ(n, 14u);
  CHECK_EQ(n, BTHOME_MAX_LEN);
  const uint8_t expected[14] = {0xD2, 0xFC,        // UUID 0xFCD2
                                0x40,              // device info: v2, plain, regular
                                0x01, 87,          // battery %
                                0x02, 0xEA, 0x08,  // temperature 22.82 C = 2282
                                0x03, 0x48, 0x14,  // humidity 51.92 % = 5192
                                0x12, 0xC5, 0x04}; // CO2 1221 ppm
  CHECK(std::memcmp(buf, expected, 14) == 0);
  CHECK_EQ(buf[14], 0xAA);  // nothing written past the packet

  // Object ids ascend (spec requirement that the old firmware violated)
  CHECK(buf[3] < buf[5] && buf[5] < buf[8] && buf[8] < buf[11]);

  // Negative temperature is a two's-complement sint16
  n = bthome_build(buf, sizeof(buf), 50, true, -5.5f, false, 0, false, 0);
  CHECK_EQ(n, 8u);
  CHECK_EQ(buf[6], 0xDA);
  CHECK_EQ(buf[7], 0xFD);

  // Missing measurements are simply omitted; battery is always present
  n = bthome_build(buf, sizeof(buf), 50, false, 0, false, 0, false, 0);
  CHECK_EQ(n, 5u);
  CHECK_EQ(buf[3], 0x01);
  CHECK_EQ(buf[4], 50);

  // Battery clamps to 0..100
  bthome_build(buf, sizeof(buf), 150, false, 0, false, 0, false, 0);
  CHECK_EQ(buf[4], 100);
  bthome_build(buf, sizeof(buf), -5, false, 0, false, 0, false, 0);
  CHECK_EQ(buf[4], 0);

  // A too-small buffer is never overrun; the needed length is still reported
  std::memset(buf, 0xAA, sizeof(buf));
  n = bthome_build(buf, 4, 87, true, 22.0f, true, 50.0f, true, 800.0f);
  CHECK_EQ(n, 14u);
  CHECK_EQ(buf[4], 0xAA);

  // Whole packet with the 3-byte flags field fits the 31-byte advertisement
  CHECK(BTHOME_MAX_LEN + 2 + 3 <= 31);
}

// ---------------------------------------------------------------------------
// RTC ring buffer
// ---------------------------------------------------------------------------
static void reset_rtc() {
  rtc_state.magic = 0;
  rtc_validate();
}

// Simulate what a power-on leaves in .rtc_noinit: arbitrary bytes.
static void fill_rtc_with_garbage(uint8_t seed) {
  uint8_t *p = reinterpret_cast<uint8_t *>(&rtc_state);
  for (size_t i = 0; i < sizeof(rtc_state); i++) p[i] = (uint8_t) (seed + i * 7);
}

static void test_rtc_validate() {
  // Power-on garbage is detected and cleared
  fill_rtc_with_garbage(0x5A);
  CHECK(!rtc_is_valid());
  rtc_validate();
  CHECK(rtc_is_valid());
  CHECK_EQ(rtc_state.magic, RTC_MAGIC_VAL);
  CHECK_EQ(rtc_state.magic_inv, (uint32_t) ~RTC_MAGIC_VAL);
  CHECK_EQ(rtc_state.version, RTC_STATE_VERSION);
  CHECK_EQ(rtc_state.count, 0);
  CHECK_EQ(rtc_state.write_idx, 0);
  CHECK_EQ(rtc_state.boot_count, 0);
  CHECK_EQ(rtc_state.batt_pct, 0);
  CHECK(rtc_state.last_batt_v == 0.0f);
  CHECK(!rtc_state.is_charging);
  CHECK_EQ(rtc_state.last_meas_ts, 0);
  CHECK(rtc_state.co2_history[0] == 0.0f);

  // A valid state is kept untouched across a wake or a reboot
  rtc_state.count = 7;
  rtc_state.write_idx = 7;
  rtc_state.boot_count = 99;
  rtc_state.last_meas_ts = 123456;
  rtc_state.co2_history[3] = 812.0f;
  rtc_validate();
  CHECK(rtc_is_valid());
  CHECK_EQ(rtc_state.count, 7);
  CHECK_EQ(rtc_state.boot_count, 99);
  CHECK_EQ(rtc_state.last_meas_ts, 123456);
  CHECK(rtc_state.co2_history[3] == 812.0f);

  // Magic alone is not enough: the inverse magic and the version must match too
  rtc_state.magic_inv = 0;
  CHECK(!rtc_is_valid());
  rtc_state.magic_inv = (uint32_t) ~RTC_MAGIC_VAL;
  rtc_state.version = RTC_STATE_VERSION + 1;
  CHECK(!rtc_is_valid());
  rtc_state.version = RTC_STATE_VERSION;
  CHECK(rtc_is_valid());

  // Out-of-range indexes make the state invalid rather than crashing
  rtc_state.count = RTC_GRAPH_POINTS + 1;
  CHECK(!rtc_is_valid());
  rtc_state.count = 7;
  rtc_state.write_idx = RTC_GRAPH_POINTS;
  CHECK(!rtc_is_valid());
  rtc_state.write_idx = 7;
  CHECK(rtc_is_valid());

  // The last-wipe diagnostic survives the reset so the reason stays readable
  rtc_state.last_wipe_reason = 9;
  rtc_state.last_wipe_wakeup = 2;
  rtc_state.last_wipe_boot = 517;
  rtc_state.magic = 0;
  rtc_validate();
  CHECK_EQ(rtc_state.last_wipe_reason, 9);
  CHECK_EQ(rtc_state.last_wipe_wakeup, 2);
  CHECK_EQ(rtc_state.last_wipe_boot, 517u);
  CHECK_EQ(rtc_state.count, 0);

  // Layout is frozen: a firmware update must not move the chart buffer
  CHECK_EQ(sizeof(RtcState), 472u);
  CHECK_EQ(offsetof(RtcState, co2_history), 48u);
  CHECK_EQ(offsetof(RtcState, step_history), 288u);
  CHECK_EQ(sizeof(rtc_state.reserved), 64u);
}

static void test_rtc_ring_buffer() {
  reset_rtc();
  CHECK(rtc_get_co2_at(0) == 0.0f);
  CHECK_EQ(rtc_get_step_at(0), 60);

  rtc_push_co2(400.0f, 60);
  rtc_push_co2(500.0f, 120);
  rtc_push_co2(600.0f, 300);
  CHECK_EQ(rtc_state.count, 3);
  CHECK(rtc_get_co2_at(0) == 600.0f);   // newest
  CHECK(rtc_get_co2_at(1) == 500.0f);
  CHECK(rtc_get_co2_at(2) == 400.0f);   // oldest
  CHECK(rtc_get_co2_at(3) == 0.0f);     // beyond count
  CHECK(rtc_get_co2_at(-1) == 0.0f);
  CHECK_EQ(rtc_get_step_at(0), 300);
  CHECK_EQ(rtc_get_step_at(2), 60);
  CHECK_EQ(rtc_get_step_at(3), 60);     // beyond count: default

  // Wraparound keeps the newest 60 in order
  reset_rtc();
  for (int i = 0; i < 70; i++) rtc_push_co2(1000.0f + i, 60);
  CHECK_EQ(rtc_state.count, RTC_GRAPH_POINTS);
  CHECK(rtc_get_co2_at(0) == 1069.0f);
  CHECK(rtc_get_co2_at(59) == 1010.0f);
  CHECK(rtc_get_co2_at(60) == 0.0f);
  CHECK_EQ(rtc_state.write_idx, 10);
  CHECK(rtc_is_valid());

  // A zero step is read back as the 60 s default
  reset_rtc();
  rtc_push_co2(700.0f, 0);
  CHECK_EQ(rtc_get_step_at(0), 60);

  // Corrupted indexes are repaired on push instead of indexing out of bounds
  reset_rtc();
  rtc_state.write_idx = 999;
  rtc_state.count = -3;
  rtc_push_co2(800.0f, 60);
  CHECK_EQ(rtc_state.write_idx, 1);
  CHECK_EQ(rtc_state.count, 1);
  CHECK(rtc_get_co2_at(0) == 800.0f);
}

int main() {
  test_battery_curve();
  test_battery_smoothing();
  test_usb_and_critical();
  test_graph_step();
  test_measurement_due();
  test_button_logic();
  test_display_helpers();
  test_graph_auto_range();
  test_graph_left_edge();
  test_battery_icon();
  test_bthome();
  test_rtc_validate();
  test_rtc_ring_buffer();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
