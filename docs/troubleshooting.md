# Troubleshooting

Problems hit while building and using this, and what fixed them.

## Power and board

| Symptom | Cause and fix |
|---|---|
| Board won't power from a USB-C charger (or "shorts out") | USB-C identification resistors missing on that port. Use the other port, or a USB-A charger and A-to-C cable. |
| 5V pin reads about 1.2 V | Bridge the **IN-OUT** pad near the USB port. |
| Only a `usbmodem` port on a Mac | Normal for the CH343 UART chip. *Tools → Get Board Info* shows VID 0x1A86. |
| Machine shows an error, pump won't run | The ESP32 is off or crashed, so the pump is blocked. Check its power and the app's *last restart* reason. |
| `espota.py: error: argument -p/--port: invalid int value: '{upload.port.properties.port}'` | Stale network port in Arduino IDE 2. Reselect *bambino at …* under Tools → Port, or restart the IDE. USB always works. |
| History says *storage unavailable* | Partition Scheme must be **16M Flash (3MB APP/9.9MB FATFS)**. Re-upload with that setting. |

## Sensors

| Symptom | Cause and fix |
|---|---|
| Temperature jumps around or reads below zero | The Bambino pulses the thermistor supply; slow sampling aliases it. Use the firmware's burst sampling and check the 22 kΩ value. |
| Pressure stuck at 0 on the screen (about −1.9 bar in the app) | The ADS1115 was reset by an electrical glitch and stopped converting. Since v7.5 it re-initialises itself automatically (see *pressure recoveries* in diagnostics). Frequent recoveries mean noise: trim and route wires. |
| Pressure stays low with the pump at 100% | The puck isn't resisting enough: grind finer. An empty pressurized basket only gives about 6 bar. A fine-grind shot in Stock mode should reach about 9.5 bar. |
| Flow reads about 0.7 ml/s with the machine in standby | How the board drives the flow meter in standby. Since v7.5 a shot needs 1.5 ml/s to start, so it's ignored. |
| GPIO 4 low at idle | Normal with the machine unplugged, or if the flow meter's rotor stopped with its output low. |
| Diode test reads about 2 V reversed instead of OL | A harmless path through the Bambino's board. Measure the diode on its own for a clean OL. |

## Scale

| Symptom | Cause and fix |
|---|---|
| Scale not found, or the ESP32 reboot-loops | Use ESP32-BLEScale with NimBLE-Arduino 2.5+, not AcaiaArduinoBLE. |
| Phone app can't connect to the scale | A scale accepts one connection, and the controller grabs it whenever the scale is on. |

## Shot logic

| Symptom | Cause and fix |
|---|---|
| Badge flips to IDLE mid-preinfusion and the shot restarts | The board pauses the pump near the end of preinfusion. Fixed in v6.3 (a shot can't end before its type is decided). |
| A flush gets treated as a shot | Check the *last decision* numbers in diagnostics. The puck needs ≥ 4 bar, or the surge plus ≥ 2 bar (constants `FIRM_PRESSURE`, `PUCK_PRESSURE`). |
| A shot gets labelled HOT WATER or STEAM | Check *last decision*. Very fast or gushing shots that never build 2 bar run stock. |

## Display

| Symptom | Cause and fix |
|---|---|
| Bright white screen, never draws | No commands reaching the controller, or it's dead. Run `tests/display_pin_toggle`, then `tests/display_id_readback`. A terminal adapter with RESET shorted to 5 V killed one display. |
| Works briefly, then white; static images fine but drawing fails | Fed 3.3 V through the 5 V regulator (J1 open). Bridge **J1** (and never use 5 V again), or power it from 5 V with J1 open. |
| Random gray/black lines or white while drawing, on long wires | Signal ringing. The firmware uses the weakest pin drive strength. Shorten wires and route them away from mains. |
| Display goes white at the end of a pump run (e.g. long hot water) | Noise as the pump switches off resets the display. Since 7.7 the firmware re-initialises it 1 s after every pump event. If it happens a lot, shorten and re-route the display wires, add a 10-100 µF capacitor across the display's VCC/GND, and make sure the snubber is installed. |
| Black flash for a moment during shots | v7.5 screen-sleep timing bug, fixed in v7.6. |
| Screen awake long after you left | See *screen last woke* in diagnostics. Opening the app counts as activity, and iOS may reload it in the background. |

## Wiring in the enclosure

Long coiled wires stuffed in the box act as antennas. They cause display glitches, phantom flow pulses and pressure-sensor resets, and press on joints. Trim to length, fold any excess flat, keep it away from the dimmer and mains wires, and make sure the lid doesn't press on anything.
