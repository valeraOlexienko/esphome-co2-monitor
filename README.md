# DIY E-Ink CO2 Monitor with ESP32, SCD41 and ESPHome

[![CI](https://github.com/valeraOlexienko/esphome-co2-monitor/actions/workflows/ci.yml/badge.svg)](https://github.com/valeraOlexienko/esphome-co2-monitor/actions/workflows/ci.yml)
[![ESPHome](https://img.shields.io/badge/ESPHome-2026.3.3-000000?logo=esphome&logoColor=white)](https://esphome.io/)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

A battery-powered indoor air quality monitor built from a LilyGo TTGO T5 ESP32 e-paper board and a Sensirion SCD41 CO2 sensor, running [ESPHome](https://esphome.io/). It shows CO2 (ppm), temperature and humidity on a 2.13" e-ink display with a 1-hour CO2 chart, runs for days to weeks on a small LiPo thanks to deep sleep, and broadcasts [BTHome v2](https://bthome.io/) over Bluetooth LE to Apple Home (via Homebridge) and Home Assistant. No cloud.

![DIY e-ink CO2 monitor on a desk showing a 1-hour CO2 chart with 1115 ppm, 20.6 °C and 53% humidity](co2-sensor/device.jpg)

## Features

- **CO2, temperature and humidity** from a Sensirion SCD41 photoacoustic NDIR sensor (400 to 5000 ppm)
- **2.13" e-ink display** that keeps showing the last reading without power, with two layouts: a big CO2 number or a 1-hour CO2 chart
- **Battery-powered with deep sleep**: wakes every 1, 2, 5 or 10 minutes for about 15 seconds per reading
- **Chart history survives** deep sleep, reboots and OTA firmware updates (ESP32 RTC memory, no flash wear)
- **Bluetooth LE BTHome v2** broadcast for Home Assistant's BTHome integration and for Apple Home through Homebridge
- **WiFi mode** with the ESPHome native API for Home Assistant and over-the-air updates
- **Li-ion battery gauge** tuned to this board, a USB charging indicator and a low-battery mode
- **One-button control** for the layout, the measurement interval and WiFi
- No cloud, no app, no account
- Pure logic covered by host unit tests, CI on every push

## Parts list (BOM)

| Part | Model | Notes |
|------|-------|-------|
| ESP32 board with e-ink display | [LilyGo TTGO T5 V2.3.1, 2.13"](https://github.com/Xinyuan-LilyGO/LilyGo-T5-Epaper-Series) | ESP32 with a 250x122 px e-paper display, LiPo charger and JST battery connector |
| CO2 sensor | [Sensirion SCD41](https://sensirion.com/products/catalog/SCD41/) breakout | CO2, temperature and humidity over I2C |
| Battery | 3.7 V LiPo | Any single-cell Li-ion/LiPo with a JST connector |
| Case (optional) | [3D-printable case](#case) | Designed for this board and sensor |
| Apple Home bridge (optional) | Raspberry Pi with [Homebridge](https://homebridge.io/) | Only needed for Apple Home |

## Wiring

The SCD41 connects to the TTGO T5 via I2C:

```
TTGO T5          SCD41
────────         ─────
3.3V  ──────────  VCC
GND   ──────────  GND
GPIO21 (SDA) ───  SDA
GPIO22 (SCL) ───  SCL
```

The e-ink display and button are built into the TTGO T5 board (no extra wiring needed).

Battery connects to the board's JST battery connector. Voltage is monitored via the built-in voltage divider on GPIO35.

## Display layouts

The two screenshots below are rendered from the firmware's drawing code with the same fonts.

### Big number
Large CO2 reading with temperature and humidity below.

![E-ink CO2 monitor screen showing 847 ppm CO2, 21.3 °C and 48% humidity, WiFi connected and charging](co2-sensor/layout0.png)

### 1-hour CO2 chart
CO2 history for the last hour with 2px lines and 5x5 dots, the current readings below. The y-axis zooms to the readings on the chart (at least 300 ppm tall, round steps labelled on the right), and a dashed line marks 1000 ppm whenever the range reaches it.

![E-ink CO2 monitor screen with a 1-hour CO2 history chart and 847 ppm, 21.3 °C, 48% humidity](co2-sensor/layout1.png)

The history is kept in the ESP32's RTC memory in a section the bootloader never re-initializes, so it survives deep sleep, reboots, watchdog resets and firmware updates. Only unplugging the battery clears it.

### Status bar (both layouts)
Interval label (`1m` / `2m` / `5m` / `10m`, or `LOW BATT` below 3.40 V) + WiFi icon + BLE icon + battery % with icon.

- WiFi icon: crossed-out = WiFi mode off, icon = connected, blank = WiFi on but not connected yet
- Lightning bolt on the battery = connected to a computer (detected via the USB-serial chip; a plain charger shows none, see below). While the device is awake it notices a plug or unplug within about 10 s; from deep sleep it shows at the next wake

## Button controls

Single physical button (GPIO39) with three actions:

| Action | Function |
|--------|----------|
| **Single click** | Switch between the big-number and chart layouts |
| **Double click** | Toggle WiFi ON/OFF (enables/disables deep sleep) |
| **Long press** (1-5s) | Cycle measurement interval: 1 min → 2 min → 5 min → 10 min |

From deep sleep the chip is off, so a double click cannot be detected. Instead:

| Action while asleep | Function |
|---------------------|----------|
| **Tap** | Wake, take a reading, switch layout, sleep again |
| **Hold ~2 s** (until the screen refreshes) | Wake and turn WiFi ON (device stays awake, OTA possible). The WiFi icon appears once connected. |

## Operating modes

### WiFi ON (always awake)
- Measures CO2/temp/humidity on the configured interval
- Publishes via ESPHome native API
- BLE advertising runs continuously
- Supports OTA firmware updates
- NTP time sync

### WiFi OFF (deep sleep)
- Wakes from deep sleep → measures → BLE advertises the fresh values while the display refreshes → sleeps
- Wake cycle takes about 15 seconds (3 s sensor warm-up, 5 s measurement, 5 s display refresh with BLE on air); the WiFi radio is never started on these wakes
- A safety net sleeps the device after 45 s even if the sensor read fails
- BLE radio is OFF during sleep
- Below 3.40 V the device shows `LOW BATT` and sleeps for an hour at a time
- Connected to a computer, the device stays awake and keeps measuring on the interval; on a plain USB charger it charges but shows no bolt and keeps its normal sleep cycle
- Battery life: days to weeks depending on interval

### Battery and charging detection
The battery divider on GPIO35 measures the cell itself, so the voltage alone cannot tell whether USB is plugged in (the TP4054 charger never lifts the cell above 4.2 V). USB presence is read from GPIO3 (U0RXD) instead: the board's CP2104 USB-serial chip is powered only by USB and drives that line high once a computer has enumerated it. A plain charger never enumerates it, so the bolt only shows on a computer port. Reading the line shortly after releasing the pull-down was tried and does not work on this board: it reads high on battery too. The percentage uses a Li-ion open-circuit curve with 3.40 V as empty, which is where this board's regulator stops working, and is lightly smoothed across wakes using RTC memory (no flash writes).

## Home Assistant and Apple Home integration

### Home Assistant
- **Bluetooth, in every mode:** Home Assistant's built-in [BTHome integration](https://www.home-assistant.io/integrations/bthome/) picks up the broadcasts through a local Bluetooth adapter or an ESPHome Bluetooth proxy in range.
- **WiFi mode:** the ESPHome native API exposes all sensors, including the battery voltage.

### Apple Home (HomeKit)
A Raspberry Pi running [Homebridge](https://homebridge.io/) with the [homebridge-bthome](https://github.com/byonchev/homebridge-bthome) plugin receives the broadcasts and exposes the sensors to Apple Home.

### BTHome payload
The device broadcasts [BTHome v2](https://bthome.io/) service data, unencrypted, in the ascending object-id order the spec requires:
- Battery (%)
- Temperature (°C)
- Humidity (%)
- CO2 (ppm)

## Setup

### Requirements
- Python 3.x
- ESPHome (`pip install esphome`)

### Steps

1. Clone this repository:
   ```bash
   git clone https://github.com/valeraOlexienko/esphome-co2-monitor.git
   cd esphome-co2-monitor
   ```

2. Create `co2-sensor/secrets.yaml`:
   ```yaml
   wifi_ssid: "your-wifi-ssid"
   wifi_password: "your-wifi-password"
   api_key: "base64-encoded-32-byte-key"
   ota_password: "your-ota-password"
   ```

   Generate an API key:
   ```bash
   python3 -c "import base64, os; print(base64.b64encode(os.urandom(32)).decode())"
   ```

3. Create `co2-sensor/local.yaml` from the example:
   ```bash
   cp co2-sensor/local.yaml.example co2-sensor/local.yaml
   ```

   Edit it with your network and display settings:
   ```yaml
   static_ip: "192.168.1.100"
   gateway: "192.168.1.1"
   subnet: "255.255.255.0"
   timezone: "America/New_York"
   display_name: "Home"
   fallback_ap_ssid: "co2-sensor-fallback"
   fallback_ap_password: "changeme"
   usb_keeps_awake: "true"
   ```

   `usb_keeps_awake: "false"` lets the device deep-sleep even while USB is plugged, which is the only way to watch the sleep path over the serial log.

4. Flash via USB (first time):
   ```bash
   python3 -m venv .venv && source .venv/bin/activate
   pip install esphome
   esphome run co2-sensor/co2-sensor.yaml
   ```

5. Subsequent updates via OTA (WiFi must be ON — double-click the button while awake, or hold it ~2 s from sleep):
   ```bash
   esphome upload co2-sensor/co2-sensor.yaml --device <your-static-ip>
   ```

## Tests

The pure logic (battery curve and smoothing, USB detection, charging icon, graph timing, geometry and auto-zoom, BTHome packet, RTC ring buffer) lives in `co2-sensor/co2_logic.h` and `co2-sensor/rtc_graph.h` and is covered by host unit tests that need only a C++17 compiler:

```bash
make -C tests test
```

CI (`.github/workflows/ci.yml`) runs the unit tests and `esphome config` on every push; a full `esphome compile` job can be started manually from the Actions tab.

## FAQ

**How long does the battery last?**
It depends mostly on the measurement interval: each reading keeps the board awake for about 15 seconds and it deep-sleeps in between. Expect days at a 1-minute interval and weeks at 5 or 10 minutes, scaled by the battery's capacity. The e-ink display needs no power to keep showing the last values.

**Does it work with Home Assistant?**
Yes. In every mode, Home Assistant's built-in BTHome integration picks up the Bluetooth broadcast through a Bluetooth adapter or an ESPHome Bluetooth proxy in range. In WiFi mode the ESPHome integration also connects directly.

**Does it work with Apple Home / HomeKit?**
Yes, through Homebridge and the homebridge-bthome plugin running on a device in Bluetooth range, such as a Raspberry Pi.

**How accurate is the CO2 reading?**
Sensirion specifies the SCD41 at ±40 to 50 ppm plus 2.5 to 5% of the reading, depending on the range, between 400 and 5000 ppm. Automatic self-calibration is enabled (the ESPHome default), so let the sensor see fresh outdoor-level air regularly, for example by airing the room.

## Troubleshooting

- `Error starting measurements` three times right after boot: expected. The ESPHome SCD4x driver starts a measurement by itself at the end of its setup, so the firmware's own trigger hits a busy sensor; the reading that follows 5 s later is valid.
- The chart cleared: only a power-on does that, i.e. unplugging the battery or pressing the RST button. Reboots, OTA updates and deep sleep keep it.
- `LOW BATT` in the footer: the cell is below 3.40 V, the device sleeps for an hour at a time until charged.
- No lightning bolt while charging from a plain USB charger: expected. USB presence comes from the USB-serial chip's TX line, which goes high only once a computer has enumerated the chip (`batt:` log line, `gpio3 hi=N/5`). The cell still charges. A bolt on a charger would need a wire from the TP4054 CHRG pin to a free GPIO.
- Watching sleep mode over serial: set `usb_keeps_awake: "false"` in `local.yaml`, flash, double-click to WiFi OFF, and keep the USB cable attached.

## Case

3D-printable case by [emariete](https://emariete.com/en/co2-meter-co2-gadget-low-power-with-lilygo-ttgo-t5-epaper-and-sensor-sensirion-scd41/):

[Tinkercad — CO2 Gadget LilyGo TTGO T5 2.13 + Sensirion SCD41](https://www.tinkercad.com/things/bTNL0jCvHew-co2-gadget-lilygo-ttgo-t5-213-sensirion-scd41)

## Similar projects

- [CO2-Gadget](https://github.com/melkati/CO2-Gadget) — Feature-rich CO2 monitor firmware (Arduino, not ESPHome) with support for multiple sensors and displays. The case design used in this project originates from the CO2-Gadget community.

## Credits

- [Terminus TTF](https://files.ax86.net/terminus-ttf/) font by Dimitar Zhekov and Tilman Blumenbach, under the SIL Open Font License 1.1
- [Material Design Icons](https://pictogrammers.com/library/mdi/) by Pictogrammers, under the Pictogrammers Free License (icons Apache 2.0)
- Case design by [emariete](https://emariete.com/)

## License

[MIT](LICENSE). The bundled fonts keep their own licenses, listed under Credits.

## Project structure

```
LICENSE               # MIT
co2-sensor/
  co2-sensor.yaml    # Main ESPHome configuration (sensors, display, BLE, deep sleep)
  co2_logic.h         # Pure logic shared by the firmware and the unit tests
  rtc_graph.h         # RTC-persistent circular buffer for CO2 history
  secrets.yaml        # WiFi/API credentials (not committed)
  local.yaml          # Local network/display settings (not committed)
  local.yaml.example  # Template for local.yaml
  fonts/              # Terminus + Material Design Icons for e-ink display
  device.jpg          # Photo of the finished monitor
  layout0.png         # Big-number layout preview
  layout1.png         # Chart layout preview
  battery-log.json    # Battery consumption test data (not committed)
tests/
  test_logic.cpp      # Host unit tests (make -C tests test)
  Makefile
.github/workflows/ci.yml  # Unit tests + esphome config on push; compile on demand
```
