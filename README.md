# CO2 Monitor

Battery-powered CO2 monitor with e-ink display, BLE broadcasting, and deep sleep for extended battery life.

Built with [ESPHome](https://esphome.io/) firmware running on ESP32.

## Hardware Components

| Component | Model | Purpose |
|-----------|-------|---------|
| MCU + Display | [LilyGo TTGO T5 V2.3.1](http://www.lilygo.cn/prod_view.aspx?TypeId=50031&Id=1150) | ESP32 with built-in 2.13" e-ink display (250x122px) |
| CO2 Sensor | [Sensirion SCD41](https://sensirion.com/products/catalog/SCD41/) | CO2 (400-5000 ppm), temperature, humidity |
| Battery | 3.7V LiPo | Any single-cell Li-Ion/LiPo with JST connector |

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

## Display Layouts

### Layout 0 — CO2 + Info
Large CO2 reading with temperature and humidity below.

![Layout 0](co2-sensor/layout0.png)

### Layout 1 — CO2 + Graph
1-hour CO2 history graph with 2px lines, 5x5 dots, dotted grid, and current readings.

The history is kept in the ESP32's RTC memory in a section the bootloader never re-initializes, so it survives deep sleep, reboots, watchdog resets and firmware updates. Only unplugging the battery clears it.

![Layout 1](co2-sensor/layout1.png)

### Bottom Bar (both layouts)
Interval label (`1m` / `2m` / `5m` / `10m`, or `LOW BATT` below 3.40 V) + WiFi icon + BLE icon + battery % with icon.

- WiFi icon: crossed-out = WiFi mode off, icon = connected, blank = WiFi on but not connected yet
- Lightning bolt on the battery = USB plugged in (detected via the USB-serial chip, see below)

## Button Controls

Single physical button (GPIO39) with three actions:

| Action | Function |
|--------|----------|
| **Single click** | Switch display layout (0 ↔ 1) |
| **Double click** | Toggle WiFi ON/OFF (enables/disables deep sleep) |
| **Long press** (1-5s) | Cycle measurement interval: 1 min → 2 min → 5 min → 10 min |

From deep sleep the chip is off, so a double click cannot be detected. Instead:

| Action while asleep | Function |
|---------------------|----------|
| **Tap** | Wake, take a reading, switch layout, sleep again |
| **Hold ~2 s** (until the screen refreshes) | Wake and turn WiFi ON (device stays awake, OTA possible). The WiFi icon appears once connected. |

## Operating Modes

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
- While USB is plugged in the device stays awake and keeps measuring on the interval
- Battery life: days to weeks depending on interval

### Battery and charging detection
The battery divider on GPIO35 measures the cell itself, so the voltage alone cannot tell whether USB is plugged in (the TP4054 charger never lifts the cell above 4.2 V). USB presence is read from GPIO3 (U0RXD) instead: the board's CP2104 USB-serial chip is powered only by USB and holds that line high while plugged in. The percentage uses a Li-ion open-circuit curve with 3.40 V as empty, which is where this board's regulator stops working, and is lightly smoothed across wakes using RTC memory (no flash writes).

## Home Integration

### BLE → Homebridge → Apple Home
The device broadcasts sensor data using [BTHome v2](https://bthome.io/) protocol via BLE advertising:
- CO2 (ppm)
- Temperature (°C)
- Humidity (%)
- Battery (%)

A Raspberry Pi running [Homebridge](https://homebridge.io/) with the [BTHome plugin](https://github.com/nicoh88/homebridge-bthome) receives the broadcasts and exposes the sensors to Apple HomeKit.

### ESPHome Native API
When WiFi is ON, the device also publishes via ESPHome's native API for integration with [Home Assistant](https://www.home-assistant.io/).

## Setup

### Requirements
- Python 3.x
- ESPHome (`pip install esphome`)

### Steps

1. Clone this repository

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

The pure logic (battery curve and smoothing, USB detection, graph timing and geometry, BTHome packet, RTC ring buffer) lives in `co2-sensor/co2_logic.h` and `co2-sensor/rtc_graph.h` and is covered by host unit tests that need only a C++17 compiler:

```bash
make -C tests test
```

CI (`.github/workflows/ci.yml`) runs the unit tests and `esphome config` on every push; a full `esphome compile` job can be started manually from the Actions tab.

## Troubleshooting

- `Error starting measurements` three times right after boot: expected. The ESPHome SCD4x driver starts a measurement by itself at the end of its setup, so the firmware's own trigger hits a busy sensor; the reading that follows 5 s later is valid.
- The chart cleared: only a power-on does that, i.e. unplugging the battery or pressing the RST button. Reboots, OTA updates and deep sleep keep it.
- `LOW BATT` in the footer: the cell is below 3.40 V, the device sleeps for an hour at a time until charged.
- No lightning bolt while charging from a plain USB charger: USB presence is read from the USB-serial chip's TX line; check the `batt:` log line (`gpio3 hi=N/5`) over serial. A reading of 0/5 on a charger means that supply does not drive the line and the bolt only works on a computer port.
- Watching sleep mode over serial: set `usb_keeps_awake: "false"` in `local.yaml`, flash, double-click to WiFi OFF, and keep the USB cable attached.

## Case

3D-printable case by [emariete](https://emariete.com/en/co2-meter-co2-gadget-low-power-with-lilygo-ttgo-t5-epaper-and-sensor-sensirion-scd41/):

[Tinkercad — CO2 Gadget LilyGo TTGO T5 2.13 + Sensirion SCD41](https://www.tinkercad.com/things/bTNL0jCvHew-co2-gadget-lilygo-ttgo-t5-213-sensirion-scd41)

## Similar Projects

- [CO2-Gadget](https://github.com/melkati/CO2-Gadget) — Feature-rich CO2 monitor firmware (Arduino, not ESPHome) with support for multiple sensors and displays. The case design used in this project originates from the CO2-Gadget community.

## Project Structure

```
co2-sensor/
  co2-sensor.yaml    # Main ESPHome configuration (sensors, display, BLE, deep sleep)
  co2_logic.h         # Pure logic shared by the firmware and the unit tests
  rtc_graph.h         # RTC-persistent circular buffer for CO2 history
  secrets.yaml        # WiFi/API credentials (not committed)
  local.yaml          # Local network/display settings (not committed)
  local.yaml.example  # Template for local.yaml
  fonts/              # Terminus + Material Design Icons for e-ink display
  layout0.png         # Layout 0 preview
  layout1.png         # Layout 1 preview
  battery-log.json    # Battery consumption test data (not committed)
tests/
  test_logic.cpp      # Host unit tests (make -C tests test)
  Makefile
.github/workflows/ci.yml  # Unit tests + esphome config on push; compile on demand
```
