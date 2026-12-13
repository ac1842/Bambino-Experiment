# Changelog

## 7.7
- Display fully re-initialised 1 s after every pump event ends (shot, hot water, steam, flush) and on every wake from sleep. This recovers from the display being reset by electrical noise when the pump switches off (white screen).

## 7.6
- Shot history stored on the controller (up to 1,000 shots): browse, view, overlay on the live graph, download CSV, delete. Dates via internet time.
- Fixed brief black screen flashes during shots (screen-sleep timing bug introduced in 7.5).
- Stricter puck check: after the flow surge, pressure must reach 2 bar (was 1), with a 5 s window (was 4), so flushes aren't mistaken for shots.
- Diagnostics show the last shot/flush decision with its numbers, and the number of shots stored.
- Wi-Fi, OTA and scale settings moved to `secrets.h`.

## 7.5
- Shot start needs 1.5 ml/s for 0.5 s (standby flow-meter noise read about 0.7 ml/s).
- Pressure sensor self-heals: the ADS1115 is re-initialised if its reading goes dead. Pressure-controlled shots run stock during a fault.
- I2C timeouts; loop watchdog (automatic restart if stuck for 5 s).
- Diagnostics line in the app: uptime, last restart reason, last screen wake, pressure recoveries.

## 7.4
- Display sleeps after N idle minutes (default 10, adjustable; 0 = never). Wakes on flow, a fast temperature rise, or app activity.

## 7.1 – 7.3
- Display reliability on long wiring: weakest pin drive strength on the display lines, 20 MHz bus, and the display re-initialised after Wi-Fi/Bluetooth start.

## 7.0
- ILI9341 display: status badge, live shot graph, flow / pressure / weight / pump tiles.

## 6.x
- 6.3: no shot restart during the board's preinfusion pause; a single decision point after preinfusion.
- 6.2: steam detected from its flow/pressure pattern instead of temperature alone.
- 6.0 / 6.1: flush detection: the pump stays at 100% until pressure proves a puck.

## 5
- Thermistor read by the ESP32's own ADC (non-blocking, every 0.5 s, including during shots). The ADS1115 reads only pressure.

## 4
- Hot water and steam detection (pump stays at 100%).

## 3
- Hybrid control: flow profile + pressure limit, pressure profile + flow limit. Lever and Classic 9 presets. Over-the-air updates. Continuous pressure sampling.

## 2
- Preinfusion hold (the Bambino's own preinfusion runs untouched). Acaia Lunar support. Target-weight alert.

## 1
- Closed-loop flow control with a web app.
