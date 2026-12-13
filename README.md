# Bambino Experiment

**DIY flow & pressure profiling for the Breville Bambino**, built around an ESP32-S3, the machine's own flow meter and thermistor, an added pressure sensor, and a web app on your phone.

<img src="docs/images/finished-machine.jpg" alt="The finished build: display on top of the Bambino, controller box beside it" width="420">

*The finished build: a 2.8" display on top of the machine, showing status, the live shot graph and flow / pressure / weight / pump. The controller lives in the box beside it.*

![System overview](docs/images/system-diagram.png)

The Bambino's own control board still runs the machine: it heats, runs its preinfusion and switches the pump. This project adds an AC dimmer in series with the pump, so an ESP32-S3 can *reduce* pump power cycle by cycle and follow a profile you choose, while watching flow, pressure, temperature and cup weight live.

> ⚠️ **This project involves mains wiring inside an appliance.** Read [Safety](docs/build-guide.md#1-safety) before starting. You do this at your own risk, and it voids the machine's warranty.

## Features

- **Flow profiles** (ml/s over time) with a **pressure limit**, and **pressure profiles** (bar over time, including a lever-style decline) with a **flow limit**. Whichever wants less pump power wins.
- **Manual power** and **Stock** modes for comparison shots.
- **The Bambino's own preinfusion runs untouched.** The controller holds the pump at 100% through it and only takes over once pressure proves there's a puck.
- **Hot water, steam and flushes are detected** and left at full pump power.
- **Web app** served by the controller (`http://bambino.local`): live graph, tiles, settings, presets. Add it to your phone's home screen.
- **2.8" colour display** on the machine: status, live shot graph, flow / pressure / weight / pump power. It sleeps after 10 idle minutes.
- **Bluetooth scale** support (Acaia Lunar tested): weight, cup flow, brew ratio, auto-tare and a target-weight alert.
- **Shot history** stored on the controller: browse past shots, overlay one on the live graph, download CSV.
- **Over-the-air updates**, a self-healing pressure sensor, a watchdog, and a diagnostics line in the app.

## Hardware at a glance

| Part | Role |
|---|---|
| ESP32-S3 dev board, N16R8 (DevKitC-1 style) | Controller, Wi-Fi, Bluetooth |
| RobotDyn AC dimmer, 8 A | Pulse-skip pump control (zero-cross + PSM) |
| ADS1115 16-bit ADC | Reads the pressure sensor |
| Pressure transducer 0-16 bar, 0.5-4.5 V, G1/4 | Teed into the pump → thermojet hose |
| Schottky diode, 10k resistors | Flow meter tap, pressure divider, thermistor tap |
| ILI9341 2.8" SPI display (optional) | On-machine screen |
| Bluetooth scale (optional) | Weight and ratio |

Full parts list, plumbing and wiring are in the **[build guide](docs/build-guide.md)**. Printable parts (screen holder, electrical box, back-panel spacer) are in [`hardware/3d-prints`](hardware/3d-prints).

### Pin map

| ESP32-S3 | Connects to |
|---|---|
| GPIO 4 | Flow meter green wire, through the Schottky diode (band toward the meter) |
| GPIO 5 / 6 | Dimmer Z-C / PSM |
| GPIO 7 | Thermistor signal, through 10k |
| GPIO 8 / 9 | ADS1115 SDA / SCL (pressure on A0, ADDR to GND) |
| GPIO 10 / 11 / 12 / 13 / 14 | Display CS / SDI (MOSI) / SCK / DC / RESET |
| GPIO 21 | Display LED (backlight) |
| GPIO 15 | Spare (button) |
| 3V3 | ADS1115, dimmer VCC, display VCC (with display jumper J1 bridged) |
| 5V | Pressure sensor + |
| GND | Everything, including the flow meter's white wire |

## Getting started

1. **Read the [build guide](docs/build-guide.md)**: safety, parts, the machine taps, the controller board and the pump wiring, then the multimeter checks.
2. **Prove the hardware** with [`firmware/bench_test`](firmware/bench_test) (Serial Monitor, type a pump power).
3. **Install the firmware**: open [`firmware/bambino_flow`](firmware/bambino_flow) in the Arduino IDE, copy `secrets.example.h` to `secrets.h`, fill in your Wi-Fi details, and upload. Board settings are at the top of the sketch.
4. **Open `http://bambino.local`** on your phone. See **[Using the app](docs/using-the-app.md)**.

Something odd? See **[Troubleshooting](docs/troubleshooting.md)**. Version history is in [CHANGELOG.md](CHANGELOG.md).

## Repository layout

```
firmware/
  bambino_flow/        main firmware (+ secrets.example.h)
  bench_test/          hardware bring-up and calibration sketch
tests/
  display_pin_toggle/  checks each display wire
  display_id_readback/ checks whether the display controller is alive
  display_signal_test/ checks display signal quality at several bus speeds
hardware/
  3d-prints/           screen holder, electrical box, back-panel spacer (STL)
docs/
  build-guide.md       parts, wiring, checks, calibration, firmware install
  using-the-app.md     modes, profiles, shot logic, tuning, history
  troubleshooting.md   problems hit during the build and their fixes
```

## Status and compatibility

Developed and used on a **US 120 V / 60 Hz Breville Bambino (non-Plus)** with an Ulka EP5FM pump. Other variants (Bambino Plus, 230 V / 50 Hz) may differ: measure everything on your own machine before connecting anything. The controller can only take power away from the pump, never add it, and never drops below 10% during a shot.

## Credits

- [EspressoVibeFlow](https://github.com/rrangnekar/espresso-vibe-flow) by rrangnekar, for proving dimmer control on the Bambino and the key findings: pulse-skip control, a 10% minimum, and not interrupting the board's preinfusion.
- [ESP32-BLEScale](https://github.com/isPointless/ESP32Arduino-BLEScale) by isPointless for Bluetooth scale support, built on NimBLE-Arduino.
- Adafruit's ADS1X15, ILI9341 and GFX libraries.

## License

[MIT](LICENSE). Use it, modify it, share it, with credit.
