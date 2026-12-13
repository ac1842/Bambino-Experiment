# Build guide

From a stock Bambino to a profiling machine. It assumes you can solder and use a multimeter; no programming experience is needed.

1. [Safety](#1-safety)
2. [Parts and tools](#2-parts-and-tools)
3. [Software setup](#3-software-setup)
4. [Tapping into the Bambino](#4-tapping-into-the-bambino)
5. [The controller board](#5-the-controller-board)
6. [Pump wiring through the dimmer](#6-pump-wiring-through-the-dimmer)
7. [The display (optional)](#7-the-display-optional)
8. [Multimeter checks before power](#8-multimeter-checks-before-power)
9. [Bench test and calibration](#9-bench-test-and-calibration)
10. [Installing the firmware](#10-installing-the-firmware)
11. [Final install](#11-final-install)

---

## 1. Safety

> **This project works on mains-powered equipment.**
> - Always unplug the machine before opening it or touching any wiring, and wait a few minutes for capacitors to discharge.
> - The dimmer's screw terminals, the pump wiring and the board's pump tab are live at mains voltage whenever the machine is plugged in, **even when it's switched off**.
> - Use mains-rated parts: 18 AWG wire rated 105 °C, fully insulated spade terminals, lever nuts. No bare metal anywhere on the mains side.
> - Keep mains and low-voltage wiring physically separated, and keep the original thermal fuse in series with the pump.
> - Opening and modifying the machine voids its warranty. If you're not comfortable working near mains wiring, have someone qualified do that part.

Habits that prevent most problems:

- **Measure before you power.** [Section 8](#8-multimeter-checks-before-power) lists continuity checks that catch shorts while they're harmless.
- **Check cheap adapter boards.** One screw-terminal breakout used in this build had two terminals shorted together from the factory, which put 5 V on a display pin and killed it. Test neighbouring terminals on any new board.
- **Connect and disconnect wires with the power off.**

## 2. Parts and tools

### Electronics

| Part | Notes |
|---|---|
| ESP32-S3 dev board, **N16R8** (ESP32-S3-WROOM-1, 16 MB flash, 8 MB PSRAM) | DevKitC-1 style, 44 pins, two USB-C ports. A YD-ESP32-S3 style clone was used. |
| Screw-terminal breakout for the S3 (optional) | Handy for development. Test for shorted terminals first. |
| ADS1115 16-bit ADC module | I2C address 0x48 (ADDR to GND). |
| RobotDyn AC dimmer module, 8 A (BTA16 triac) | Z-C and PSM pins. Must match your mains voltage. |
| RC snubber: 100 Ω (½-1 W) + 100 nF **X2** capacitor, or a snubber module | Across the pump; protects the dimmer's triac. |
| Pressure transducer 0-1.6 MPa (0-16 bar), 0.5-4.5 V output, 5 V supply, G1/4 | 3-wire, stainless. |
| Schottky diode 1N5819 | Flow meter tap (a 1N4007 works as a stand-in). |
| 4 × 10 kΩ resistors | Pressure divider (10k + 2 × 10k) and the thermistor tap. |
| Perfboard, 22 AWG wire, headers | Breadboard-style strip boards work well. |
| ILI9341 2.8" SPI display (optional) | The common red-PCB module. Buy two; the flex cable is fragile. |
| Bluetooth scale (optional) | Acaia Lunar tested; the scale library supports many others. |
| 5 V USB charger and cable | Powers the controller 24/7 (about 0.5 W). Use a brand-name charger. |

### Plumbing (pressure sensor)

| Part | Notes |
|---|---|
| Brass tee, 1/4" NPT female on all three ports | Goes in the braided hose between pump and thermojet. |
| Two 1/4" hose barbs × 1/4" NPT male | 1/4" barbs fit the Bambino's 6 mm ID / 8 mm OD hose. |
| G1/4 female × 1/4" NPT male adapter | The sensor's G1/4 (BSPP) thread isn't NPT. |
| Two small hose clamps, PTFE tape | PTFE on NPT threads only; the G1/4 joint seals with its washer. |

### Mains wiring

18 AWG wire rated 105 °C, insulated 4.8 mm (3/16") spade terminals (female and male), WAGO 221 lever nuts, and a flame-retardant enclosure (ABS, UL94-V0).

### Tools

Soldering iron, multimeter (continuity, resistance, voltage, diode modes), wire strippers, crimper, screwdrivers, and a Mac or PC with the Arduino IDE 2.

## 3. Software setup

1. Install **Arduino IDE 2**.
2. **Mac only:** if compiling complains about `xcode-select` or developer tools, run `xcode-select --install` in Terminal.
3. **Tools → Board → Boards Manager**: install **esp32 by Espressif Systems**.
4. **Sketch → Include Library → Manage Libraries**: install
   - **Adafruit ADS1X15**
   - **Adafruit ILI9341** and **Adafruit GFX** (for the display)
   - **NimBLE-Arduino** 2.5 or later
   - **ESP32-BLEScale** by isPointless, 2.0 or later. If it's not listed, download the ZIP from [GitHub](https://github.com/isPointless/ESP32Arduino-BLEScale) and use *Sketch → Include Library → Add .ZIP Library*.

> The AcaiaArduinoBLE library (built on ArduinoBLE) was tried first: it couldn't find the scale, then crashed the ESP32 in a watchdog reboot loop. ESP32-BLEScale with NimBLE works reliably.

### Board settings (Tools menu)

| Setting | Value |
|---|---|
| Board | ESP32S3 Dev Module |
| USB CDC On Boot | Disabled (uploads and Serial Monitor use the UART USB port) |
| Flash Size | 16MB (128Mb) |
| PSRAM | OPI PSRAM |
| Partition Scheme | **16M Flash (3MB APP/9.9MB FATFS)** (room for OTA updates *and* shot history) |
| Port | The UART port. On a Mac it shows as `/dev/cu.usbmodem…` (CH343 chip, VID 0x1A86). |

### Board quirks

- **Two USB-C ports.** One goes through a USB-UART chip (uploads, Serial Monitor). The other is the S3's native USB. Both power the board.
- **5V pin reads about 1 V?** Some boards don't connect USB 5 V to the 5V pin. Bridge the solder pad labelled **IN-OUT** near a USB port. On this build: 1.2 V before, 4.73 V after. The pressure sensor needs it.
- **USB-C charger won't power it?** USB-C chargers only switch on when the device has identification resistors on the port, and clone boards often omit them on one port. Use the port that works, or a USB-A charger with an A-to-C cable.
- **One power source at a time.** Unplug the charger before connecting the computer.
- **Pins to avoid:** 0, 3, 45, 46 (boot strapping), 19 / 20 (native USB), 35-37 (PSRAM), 48 (RGB LED). Analog inputs must be ADC1 pins (GPIO 1-10), because ADC2 stops working while Wi-Fi is on.

## 4. Tapping into the Bambino

> Unplug the machine. All taps here are on the board's low-voltage side, isolated from mains by the board's power supply. Confirm it: with the machine unplugged, each flow meter pin should read OL to both plug prongs.

### 4.1 Flow meter

A Hall-effect flow meter on a 3-wire plug. Measured with the machine on and idle (relative to the white wire):

| Wire | Function | Use |
|---|---|---|
| Red | +12.7 V supply | **Never connect** (it would destroy the ESP32). |
| White | Ground | To the ESP32's GND (a common ground is required). |
| Green | Signal: open collector, about 9 V idle, pulses with flow | Through the Schottky diode to GPIO 4. |

The board pulls the green wire up to about 9 V. The diode only lets it pull GPIO 4 *down*. GPIO 4's internal pull-up supplies the 3.3 V high level. **Diode orientation:** anode at GPIO 4, banded end toward the green wire. Splice into the wires (solder + heat shrink) without cutting them, so the Bambino still reads its meter.

Calibration: **2650 pulses per litre** (falling edges), within a few ml of a scale. Recheck yours in [Section 9](#9-bench-test-and-calibration).

> In standby, the Bambino's board drives the flow meter in a way that reads as about 0.7 ml/s of phantom flow. The firmware ignores anything below 1.5 ml/s when deciding whether a shot has started.

### 4.2 Thermistor

The thermojet sensor is a 50 kΩ NTC on a blue 2-pin JST-XH plug. The **left pin is the signal** (the right is the board's 3.3 V), with about 22 kΩ to ground on the board. Tap the signal wire through a **10 kΩ resistor** to **GPIO 7**.

- The 10k protects the Bambino's own reading, which controls its heater. Nothing on the ESP32 side can disturb it.
- The board **pulses** the thermistor supply. The firmware samples fast and averages only the "on" samples. Slow sampling gives meaningless readings.
- Keep the ESP32 powered whenever the machine is on.
- Calibration used: 53.65 kΩ at 22.2 °C, Beta 3950. About 100 °C for hot water and 130 °C for steam. The ESP32's ADC tops out around 125-130 °C.
- Optionally also connect the tap to ADS1115 A1. It's harmless (both are inputs) but unused.

### 4.3 Pressure sensor plumbing

<img src="images/inside-pressure-tee.jpg" alt="Inside the Bambino: brass tee with the pressure sensor, the Ulka pump and lever-nut connections" width="420">

*Inside the machine (side panel off): the brass tee and stainless pressure sensor in the pump → thermojet line at the top, the Ulka EP5FM pump in the middle, and the lever-nut mains connections at the bottom. The flow meter plug and the thermistor tap run up the left side to the control board.*

Install the tee in the braided hose **between the pump outlet and the thermojet**: cut the hose, thread the barbs and the G1/4 adapter into the tee (PTFE on NPT only), screw in the sensor with its washer, push the hose onto the barbs, clamp them, and leak-test through a full-pressure shot. The sensor reads pump-outlet pressure, slightly above and slightly ahead of the puck. That's fine for control.

## 5. The controller board

![Signal wiring](images/signal-wiring.png)

<img src="images/perfboard-ads1115.jpg" alt="Controller perfboard with ADS1115, divider resistors, Schottky diode and thermistor resistor" width="520">

*The controller board: the ADS1115 along the top edge, the three divider resistors at top left, the Schottky diode for the flow tap in the middle, and the thermistor's 10k series resistor at right. (Breadboard-style strips: each resistor bridges two different strips.)*

- **Pressure divider:** the sensor gives up to 4.5 V, but the ADS1115 runs on 3.3 V and must never see more than its supply. The 10k/20k divider scales 4.5 V to 3.0 V, and the firmware multiplies back by 1.5. Sensor red → 5V, black → GND.
- **ADS1115:** VDD 3V3, GND, ADDR → GND (address 0x48), SDA → GPIO 8, SCL → GPIO 9, divider midpoint → A0.
- **Breadboard-style perfboard:** every hole in a 5-hole strip is connected. A resistor's legs must sit in different strips, or it's shorted out.
- **Power rails:** the S3 has only a couple of 3V3 pins. Make 3V3, 5V and GND rails on spare perfboard strips and feed every device from those.
- Tape over the perfboard's solder side (Kapton is ideal) so it can't short against anything.

## 6. Pump wiring through the dimmer

> Machine unplugged for every step. Insulated terminals and 18 AWG 105 °C wire throughout.

The dimmer goes **in series** with the pump: board pump tab → dimmer → orange wire → thermal fuse → pump.

<img src="images/bench-controller-dimmer.jpg" alt="Bench wiring: ESP32-S3 on a screw-terminal breakout, perfboard, RobotDyn dimmer and snubber module" width="520">

*Development wiring on the bench: the ESP32-S3 on a screw-terminal breakout, the controller perfboard (left), the RobotDyn dimmer with its four low-voltage pins wired to the S3, and the RC snubber module (right, in clear heat shrink). For the final install, trim every wire to length (see [Final install](#11-final-install)).*

1. **Identify the dimmer terminals** by their labels: AC input L, N, and the switched output (OUT/LOAD). N on the input passes straight through; the switched output has no continuity to either input.
2. **Free the pump wire:** pull the orange wire off the board's 4.8 mm pump tab. Its thermal fuse stays in place.
3. **Board tab → dimmer L:** a short wire with a female 4.8 mm insulated spade on the tab.
4. **Dimmer output → orange wire:** a wire to a male 4.8 mm insulated spade, and plug the orange wire onto it.
5. **Neutral → dimmer N:** needed only for zero-cross detection (almost no current). Identify neutral (continuity to the wide prong of a US plug) and piggyback with a lever nut.
6. **Snubber** across the dimmer's switched output and N (electrically across the pump). No polarity. Insulate a home-made one.
7. **Low-voltage side:** dimmer VCC → **3V3** (keeps the Z-C signal at a safe 3.3 V), GND → GND, Z-C → GPIO 5, PSM → GPIO 6.
8. **Secure everything:** mount the dimmer away from the thermojet and metal, tug-test every terminal, and keep low-voltage wires away from mains terminals.

With no bypass, the pump only runs while the ESP32 is powered and holding PSM high. If the ESP32 is off, the pump is blocked and the Bambino may show an error. That's the safe failure. An optional double-pole switch can bypass the dimmer for pure stock operation.

## 7. The display (optional)

The common red-PCB 2.8" ILI9341 module (SPI, 320×240).

| Display pin | ESP32-S3 |
|---|---|
| VCC | 3V3 rail (**with jumper J1 bridged**, see below) |
| GND | GND, a short direct wire |
| CS | GPIO 10 |
| RESET | GPIO 14 |
| DC (D/C, RS) | GPIO 13 |
| SDI (MOSI) | GPIO 11 |
| SCK | GPIO 12 |
| LED (backlight) | GPIO 21 (lets the firmware turn the backlight off when the screen sleeps) |
| SDO (MISO), touch pins | Not connected |

Hard-won lessons from this build:

- **Jumper J1 decides the supply voltage.** With J1 **open**, VCC goes through an onboard regulator meant for **5 V** input. Fed 3.3 V that way, the display chip gets only about 3.1 V, sagging further while drawing, and it glitches or resets itself into a white screen. Either power it from **5 V with J1 open**, or from **3.3 V with J1 bridged** with solder. **Never put 5 V on a display with J1 bridged.**
- **Long wires ring.** In a tidy permanent harness, the fast signal edges ring and cross-talk, which shows as random gray or black lines, or a white screen, during drawing. The firmware sets the display pins to their weakest drive strength to soften the edges, which fixed it. Keep the display wires short anyway.
- **The flex ribbon** between the glass and the PCB is the most fragile part. Mount the display rigidly before wiring so the flex never moves.
- **5 V on any logic pin kills it** (that's what happened to the first one).
- Test tools: [`tests/display_pin_toggle`](../tests/display_pin_toggle) checks each wire, [`tests/display_id_readback`](../tests/display_id_readback) checks whether the controller is alive, and [`tests/display_signal_test`](../tests/display_signal_test) checks signal quality at several speeds.

## 8. Multimeter checks before power

Machine **unplugged**, USB **unplugged**.

**Mains wiring**

| Measure | Expect |
|---|---|
| Board pump tab → dimmer L | 0 Ω |
| Dimmer output → orange wire at the pump (past the thermal fuse) | 0 Ω |
| Dimmer N → plug's wide prong | 0 Ω |
| Plug narrow ↔ wide prong | not 0 Ω |
| Dimmer output → N | A reading through the pump coil. It has a diode, so maybe OL one way. That's normal. |

**Isolation (most important):** dimmer VCC / GND / Z-C / PSM, ESP32 GND / 3V3, and the pressure sensor body and signal must all read **OL** to every dimmer screw terminal and every plug prong.

**Low-voltage side**

| Measure | Expect |
|---|---|
| 3V3 ↔ GND, 5V ↔ GND, 3V3 ↔ 5V | not near 0 Ω |
| Each used terminal ↔ its neighbours | OL |
| Every wire end to end (pin map) | 0 Ω |
| Pressure signal → A0 / A0 → GND | about 10 kΩ / about 20 kΩ |
| Thermistor wire → GPIO 7 | about 10 kΩ |
| Diode mode, red on GPIO 4, black on the green wire | 0.2 V (1N5819) or about 0.6 V (1N4007). Reversed may show about 2 V instead of OL: a harmless path through the Bambino's board. |

**First power-up on USB** (machine still unplugged): 3V3 about 3.3 V, 5V about 4.7 V, ADS1115 VDD 3.3 V, A0 about 0.32-0.34 V, nothing warm.

Readings that look wrong but aren't:

- **GPIO 4 well below 3.3 V with the machine unplugged:** current flows through the diode into the unpowered board. It's fine with the machine on, unless the meter's rotor stopped with its output low.
- **Zero-cross at about 120/s even with the pump off:** leakage through the board's own snubber. That's why shots are detected from flow, not zero-cross.

## 9. Bench test and calibration

<img src="images/bench-test-machine-open.jpg" alt="Bench test: controller and dimmer on the bench wired into the open Bambino" width="560">

*Bench testing with the machine open: everything proven on the bench before being boxed up.*

Upload [`firmware/bench_test`](../firmware/bench_test) over USB and open the Serial Monitor (115200 baud, line ending *Newline*).

1. You should see `ADS1115 found at 0x48` and a status line twice a second.
2. Plug in the machine: **ZC** should read about 120/s (60 Hz mains).
3. **Pressure zero:** idle, no pressure. Multiply the A0 voltage by 1.5 to get **V_ZERO** (e.g. 0.322 V → 0.483).
4. **Flow:** type `r`, dispense hot water into a cup on a scale, and compare *vol* with the weight. If they differ, new `PULSES_PER_LITER = 2650 × reported ÷ actual`.
5. **Pump control:** start hot water, then type `50`: flow drops and the pump sounds choppier. Try `20`, then `100`.
6. **Temperature:** about 60 °C idle, about 100 °C hot water, about 130 °C steam.

Measured on the original machine: 2650 pulses/L; V_ZERO 0.483 V on the S3's 4.73 V supply (the sensor output scales with its supply); a choked shot reached 9.6-9.8 bar; hot water through the wand ran at about 3 ml/s and about 0.25 bar.

## 10. Installing the firmware

1. Open [`firmware/bambino_flow/bambino_flow.ino`](../firmware/bambino_flow) in the Arduino IDE.
2. In the same folder, copy **`secrets.example.h` to `secrets.h`** and fill in your Wi-Fi name and password (2.4 GHz), an OTA password, and optionally your scale's address. `secrets.h` is git-ignored, so it never gets committed.
3. In the sketch, set **V_ZERO** and **PULSES_PER_LITER** to your values from Section 9.
4. Check the board settings (Section 3), especially the **partition scheme**, then upload over USB.
5. The Serial Monitor prints the address. On your phone (same Wi-Fi) open **http://bambino.local** or the IP shown, and add it to your home screen.
6. If Wi-Fi fails, the controller makes its own network **Bambino-Flow** (password `espresso123`). Join it and open `http://192.168.4.1`.

The very first boot formats the history storage, which can take 10-30 seconds.

### Updating over Wi-Fi

**Tools → Port →** under *Network ports*, choose **bambino at 192.168.x.x**, click Upload with the machine idle (never mid-shot), and enter your OTA password. The controller reboots by itself. If the port is missing, or you get `{upload.port.properties.port}`, reselect the port or restart the IDE; USB always works. Saved shots and settings survive updates.

## 11. Final install

- The electronics make about 1 W, so a sealed box needs no vents. Placement matters more: the **N16R8 module is rated to only about 65 °C**, so keep it away from the thermojet and steam path.
- **Trim wires to length.** Long coiled wires act as antennas: they cause display glitches, phantom flow pulses and pressure sensor resets. Fold any excess flat, away from the dimmer and mains wiring, and make sure the lid doesn't press on boards or terminals.
- Use a flame-retardant box, keep the mains side separated, and tape or stand off solder sides.
- **3D-printed parts** are in [`hardware/3d-prints`](../hardware/3d-prints): a screen holder for the top of the machine, the electrical box, and a back-panel spacer (the pressure sensor stops the back panel closing properly without it). The holder and box take M3 brass heat-set inserts.
- Leave the controller powered 24/7 from a brand-name charger (about 0.5 W).
- Anyone on your Wi-Fi can open the settings page. Firmware uploads need the OTA password.
