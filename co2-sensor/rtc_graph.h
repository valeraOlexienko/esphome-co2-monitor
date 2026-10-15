// rtc_graph.h — RTC memory for CO2 history across deep sleep cycles AND resets
//
// Everything lives in ONE struct placed in the .rtc_noinit section
// (RTC_NOINIT_ATTR). Unlike RTC_DATA_ATTR, that section is NOT part of the
// firmware image, so the bootloader never re-initializes it: the chart
// survives deep sleep, OTA updates, esp_restart(), watchdog resets and panics.
// Only a real power-on (battery unplugged) leaves garbage behind, which the
// magic pair + version check detects.
//
// The layout is frozen (static_asserts below) so a firmware update does not
// move fields around; add new fields by carving them out of `reserved`.
#pragma once
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/time.h>

// Host unit tests (tests/) include this file without ESP-IDF: plain global.
#ifndef RTC_NOINIT_ATTR
#define RTC_NOINIT_ATTR
#endif

// 60 points = always 1h window
// (60pts @ 1min, 30pts @ 2min, 12pts @ 5min, 6pts @ 10min visible on graph)
#define RTC_GRAPH_POINTS 60
#define RTC_MAGIC_VAL 0xC02A1234u
#define RTC_STATE_VERSION 1u

struct RtcState {
    uint32_t magic;            // RTC_MAGIC_VAL when valid
    uint32_t magic_inv;        // ~RTC_MAGIC_VAL when valid (power-on garbage cannot match both)
    uint32_t version;          // RTC_STATE_VERSION; bump when the layout changes
    int32_t  write_idx;        // ring buffer write position
    int32_t  count;            // number of valid points (0..RTC_GRAPH_POINTS)
    int32_t  boot_count;
    int32_t  batt_pct;         // last displayed battery %
    float    last_batt_v;      // last battery voltage
    int64_t  last_meas_ts;     // RTC-backed clock stamp (s) of the last reading
    uint8_t  is_charging;
    uint8_t  last_wipe_reason; // esp_reset_reason_t at the boot that found the state invalid
    uint8_t  last_wipe_wakeup; // esp_sleep_wakeup_cause_t at that boot
    uint8_t  pad0;
    uint32_t last_wipe_boot;   // boot_count value at that boot (0 when unknown)
    float    co2_history[RTC_GRAPH_POINTS];
    uint16_t step_history[RTC_GRAPH_POINTS];  // seconds since the previous point
    uint8_t  reserved[64];     // room for future fields without shifting the layout
};

// Layout lock: any change here is a deliberate RTC_STATE_VERSION bump.
static_assert(offsetof(RtcState, last_meas_ts) == 32, "RtcState layout changed");
static_assert(offsetof(RtcState, co2_history) == 48, "RtcState layout changed");
static_assert(offsetof(RtcState, step_history) == 288, "RtcState layout changed");
static_assert(offsetof(RtcState, reserved) == 408, "RtcState layout changed");
static_assert(sizeof(RtcState) == 472, "RtcState layout changed");

RTC_NOINIT_ATTR RtcState rtc_state;

// Seconds on the RTC-backed system clock (since power-on, or epoch after SNTP)
inline int64_t rtc_now_s() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (int64_t)tv.tv_sec;
}

// True when the struct carries a state written by this firmware layout.
inline bool rtc_is_valid() {
    return rtc_state.magic == RTC_MAGIC_VAL &&
           rtc_state.magic_inv == (uint32_t)~RTC_MAGIC_VAL &&
           rtc_state.version == RTC_STATE_VERSION &&
           rtc_state.count >= 0 && rtc_state.count <= RTC_GRAPH_POINTS &&
           rtc_state.write_idx >= 0 && rtc_state.write_idx < RTC_GRAPH_POINTS;
}

// Call once in on_boot — resets garbage after a power-on or a layout change.
// The last-wipe diagnostic fields are kept so the reason stays readable.
inline void rtc_validate() {
    if (rtc_is_valid()) return;
    uint8_t  reason = rtc_state.last_wipe_reason;
    uint8_t  wakeup = rtc_state.last_wipe_wakeup;
    uint32_t boot   = rtc_state.last_wipe_boot;
    memset(&rtc_state, 0, sizeof(rtc_state));
    rtc_state.magic     = RTC_MAGIC_VAL;
    rtc_state.magic_inv = (uint32_t)~RTC_MAGIC_VAL;
    rtc_state.version   = RTC_STATE_VERSION;
    rtc_state.last_wipe_reason = reason;
    rtc_state.last_wipe_wakeup = wakeup;
    rtc_state.last_wipe_boot   = boot;
}

inline void rtc_push_co2(float val, uint16_t step_secs) {
    // Guard: never trust indexes blindly
    if (rtc_state.write_idx < 0 || rtc_state.write_idx >= RTC_GRAPH_POINTS) rtc_state.write_idx = 0;
    if (rtc_state.count < 0 || rtc_state.count > RTC_GRAPH_POINTS) rtc_state.count = 0;
    rtc_state.co2_history[rtc_state.write_idx] = val;
    rtc_state.step_history[rtc_state.write_idx] = step_secs;
    rtc_state.write_idx = (rtc_state.write_idx + 1) % RTC_GRAPH_POINTS;
    if (rtc_state.count < RTC_GRAPH_POINTS) rtc_state.count++;
}

// age=0 → newest reading, age=count-1 → oldest
inline float rtc_get_co2_at(int age) {
    if (age < 0 || age >= rtc_state.count || rtc_state.count == 0) return 0.0f;
    int idx = ((rtc_state.write_idx - 1 - age) % RTC_GRAPH_POINTS + RTC_GRAPH_POINTS) % RTC_GRAPH_POINTS;
    return rtc_state.co2_history[idx];
}

// Get the interval (seconds) that was active when this reading was taken
inline uint16_t rtc_get_step_at(int age) {
    if (age < 0 || age >= rtc_state.count || rtc_state.count == 0) return 60;
    int idx = ((rtc_state.write_idx - 1 - age) % RTC_GRAPH_POINTS + RTC_GRAPH_POINTS) % RTC_GRAPH_POINTS;
    return rtc_state.step_history[idx] > 0 ? rtc_state.step_history[idx] : 60;
}
