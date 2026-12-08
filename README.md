# Door Surveillance Screen

An ESPHome door panel for an ESP32-S3 with a 480x480 RGB display. It shows a
low-latency live camera feed when someone is at the door and an animated weather
page when the door opens. Everything is rendered natively with LVGL, and every
setting — including which Home Assistant entities to use — is chosen from
dropdown menus on the device page in Home Assistant. No YAML editing is needed
after the first flash.

## Features

- 📹 **Low-latency camera feed** — MJPEG from [go2rtc](https://github.com/AlexxIT/go2rtc),
  decoded with Espressif's SIMD-accelerated JPEG decoder (`esp_new_jpeg`). The
  connection stays open while the screen is off (incoming frames are discarded), so
  the picture appears instantly when the screen wakes up. Stale frames are skipped,
  so the panel always shows the newest one.
- 🚶 **Opens automatically on motion** — pick one or more motion sensors; the camera
  page opens when any of them triggers and can stay on while motion continues.
- 🌦️ **Animated weather page** — the sky colour follows the condition and time of
  day, clouds drift in two layers at different speeds, with rain, snow, rotating sun
  rays, twinkling stars, fog, wind and lightning effects. A large clock and date,
  current temperature, humidity, wind and pressure, plus a 6-step forecast with a
  temperature curve. Works with hourly and 3-hourly forecast providers (the real
  forecast hours are shown, and past entries are skipped). The animation runs only
  while the weather page is visible, so it never slows down the camera.
- 🚪 **Door sensor** — when the door opens, the screen wakes up on the weather page.
- 🔘 **Optional on-screen button** — run a script or scene, press a button, toggle a
  switch/light/cover or unlock a lock from the camera page (e.g. a gate opener). It is
  hidden unless you choose an entity, and can require a long press to avoid accidents.
- ⚙️ **Configured from Home Assistant** — entities are chosen from lists, not typed.
  Changes apply without a reboot.
- ☀️ **Day / night brightness** — separate sliders; `sun.sun` decides which one applies.
- 🩺 **Diagnostics** — camera frame rate, decode errors and age of the last frame. A
  "No camera connection" message appears on screen if the picture stops.

## Hardware

Built and tested on the **[Waveshare ESP32-S3-Touch-LCD-4B](https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-4B)**
("ESP32-S3 Smart 86 Box Development Board"), a 4" wall panel that fits a standard
86-type wall box.

| Part | Details |
|---|---|
| MCU | ESP32-S3-WROOM-1-N16R8 (16 MB flash, 8 MB octal PSRAM) |
| Display | 4" 480x480 IPS, ST7701 driver, 16-bit RGB interface |
| Touch | GT911, 5-point capacitive (I²C 0x14) |
| I/O expander | TCA9554 (I²C 0x20) — EXIO0/1/2 drive the display's init SPI (CS/MOSI/CLK) |
| I²C bus | SDA GPIO47, SCL GPIO48 |
| Backlight | PWM on GPIO4 |

The board also has an audio codec, microphones, an IMU, an RTC and a PMIC; this
project does not use them. The configuration should work on other ST7701 480x480
ESP32-S3 panels after adjusting the `display`, `i2c`, `pca9554` and `output` sections.

## Repository layout

```
door-surveillance-screen.yaml    ESPHome device configuration
door_screen/door_screen.h        Helpers: HA state cache, menus, time, icons
door_screen/weather_scene.h      Animated weather scene and forecast curve
components/mjpeg_stream/         External component: MJPEG client + JPEG decoder
secrets.yaml.example             Secrets used by the configuration
go2rtc.yaml.example              Recommended go2rtc stream for the panel
```

## Installation

1. **Copy the files** into your ESPHome configuration folder (e.g. `/config/esphome/`
   on Home Assistant), keeping the folder structure: `door-surveillance-screen.yaml`,
   `door_screen/` and `components/mjpeg_stream/`.
2. **Add the secrets** from `secrets.yaml.example` to your `secrets.yaml`
   (`door_screen_api_key` must be a 32-byte base64 key — the ESPHome dashboard
   generates one when you create a new device).
3. **Set up the camera stream** in go2rtc (see below) and, if needed, change
   `camera_stream_url` in the `substitutions` (you can also change it later from HA).
4. **Flash** the device (first time over USB, then over the air).
5. **Adopt it in Home Assistant**, then open *Settings → Devices & services → ESPHome →
   (device) → Configure* and enable **"Allow the device to perform Home Assistant
   actions"**. The entity lists are loaded through an action, so this is required.
6. On the device page, under **Configuration**, choose your entities:

| Setting | What it does |
|---|---|
| **Motion Sensors** | Multi-select. Picking a sensor adds it (✓), picking a ✓ one removes it. The first row shows a summary ("Selected: 3 sensors"). Up to ~12 sensors. |
| **Door Sensor** | When it opens, the screen shows the weather page. |
| **Weather** | A weather entity that supports `weather.get_forecasts` (hourly). |
| **Button** | Optional. Leave it on "— None —" to hide the on-screen button. |
| **Button: Hold to Run** | On: the button needs a long press. Off: a single tap. |
| **Camera Stream URL** | MJPEG stream, 480x480. |
| **Screen Timeout** | Seconds before the screen turns off. |
| **Day / Night Brightness** | Backlight level before and after sunset. |
| **Keep On While Motion** | Keeps the camera page on while motion is detected. |

Other entities: **Screen** (switch), **Show Camera** / **Show Weather** (buttons),
**Auto Screen: Camera on Motion** / **Auto Screen: Weather on Door Open** (switches to
disable the automatic behaviour), **Front Door Motion** (combined motion state) and
**Panel Brightness**.

### How the entity lists work

Home Assistant does not yet offer an entity picker for ESPHome devices, so the device
builds its own: after connecting it asks HA to call the device's
`esphome.<device_name>_load_entity_lists` action with a set of templates. HA renders
them (all binary sensors, weather entities and runnable entities) and sends the lists
back, and the device fills the dropdowns. Nothing has to be created in HA.

When a selection changes, the device briefly reconnects to HA (~4 s after the change)
so HA picks up new menu options and subscriptions. The change shows up in HA within
20–30 seconds; meanwhile the menu may show "Unknown". The device never reboots for this.

## go2rtc configuration (recommended)

The ESP32-S3 can decode a small MJPEG stream quickly, but not the camera's main
stream. Let go2rtc crop and scale the camera's **substream** to 480x480 at ~4 fps:

```yaml
preload:
  door_panel: "video"   # keep the stream warm so the first frame is instant

streams:
  door_camera_sub:
    - rtsp://USERNAME:PASSWORD@CAMERA_IP:554/stream2   # the camera's low-res substream
  door_panel:
    - "ffmpeg:door_camera_sub#video=mjpeg#raw=-r 4 -q:v 6 -vf crop=ih:ih,scale=480:480"
```

Then use `http://<go2rtc-host>:1984/api/stream.mjpeg?src=door_panel` as the
**Camera Stream URL**. Note that go2rtc ignores `#fps=` and `#q:v=` for the ffmpeg
source; use `#raw=` as shown. A full example is in `go2rtc.yaml.example`.

## How it works

- **Persistent stream** — the `mjpeg_stream` component reads the stream in its own
  FreeRTOS task. While the screen is off it keeps the connection and discards data,
  so there is no reconnect delay and go2rtc keeps ffmpeg running.
- **Newest frame only** — a frame that arrives in under 30 ms was already waiting in
  the TCP queue, so a newer one is right behind it; such frames are skipped.
- **State cache** — the device subscribes to each selected entity once and keeps the
  latest states in memory, so settings can change at runtime without a reboot.
- **Animation budget** — the weather scene is a single LVGL timer at 20 fps that
  only runs while the weather page is visible.

## License

MIT — see [LICENSE](LICENSE).
