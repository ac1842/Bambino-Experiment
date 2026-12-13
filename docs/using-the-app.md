# Using the app

Open **http://bambino.local** (or the controller's IP) on any device on the same Wi-Fi. In Safari, *Share → Add to Home Screen* makes it open like an app.

## The screen

- **Badge:** IDLE, PREINFUSION, SHOT (controller active), HOT WATER, STEAM, FLUSH, or a flashing **STOP!** when the cup reaches your target weight.
- **Tiles:** flow, pressure, pump %, target, weight, cup flow (g/s), shot time, temperature, brew ratio. The pump tile says *(limit)* while a safety limit is in charge.
- **Graph:** flow (blue, left axis 0-8 ml/s), pressure (orange, right axis 0-12 bar), weight (purple, 0-60 g), pump power (green), and dashed targets. A dotted line marks the end of preinfusion. Each shot plots from zero and stays until the next one.
- **Diagnostics line** (bottom): uptime, reason for the last restart, what last woke the display, pressure-sensor recoveries, the last shot/flush decision with its numbers, and shots stored.

The display on the machine shows the same status, graph and main numbers. It sleeps after the idle time set in the app (default 10 minutes, 0 = never), and wakes on flow, the thermojet heating up, or opening or saving in the app.

## Modes

| Mode | What it does |
|---|---|
| Stock | Pump always at 100%: the machine behaves as if unmodified. |
| Manual power | Fixed pump power after preinfusion (10-100%). |
| Flow profile + pressure limit | Follows a flow profile (ml/s). The pressure limit (0 = off) takes over if pressure would exceed it. |
| Pressure profile + flow limit | Follows a pressure profile (bar). The flow limit (0 = off) catches gushers and channels. |

## Writing profiles

A profile is a list of `seconds:value` points separated by commas. Time starts **at the end of preinfusion**; values are interpolated in straight lines and the last value is held.

| Preset | Profile | Meaning |
|---|---|---|
| Flat 1.5 | `0:1.5` | Steady 1.5 ml/s |
| Declining | `0:2.5,20:1.5` | 2.5 easing to 1.5 ml/s by 20 s |
| Ramp up | `0:1.5,6:2.5` | Gentle start, then faster |
| Classic 9 | `0:9` | Flat 9 bar |
| Lever | `0:3,2:9,8:9,30:4` | Ramp to 9 bar, hold, decline to 4 bar (pair with a 3 ml/s flow limit) |
| Gentle 6 | `0:6` | Flat 6 bar |

Tap a preset (it also switches the mode), adjust, then tap **Save**.

## Other settings

| Setting | Meaning |
|---|---|
| Preinfusion hold | Seconds at 100% so the Bambino's own preinfusion runs untouched (6 s; the board switches to full power at about 5.5 s). |
| Flow / Press Kp, Ki | Controller gains. Defaults: flow 8 / 12, pressure 5 / 8. |
| Dose, Target out | For the ratio tile and the STOP! alert. The controller can't end a shot (the Bambino's board decides), so you still press the button. |
| Screen sleep | Minutes of inactivity before the display sleeps (0 = never). |
| Auto-detect | Leave on. Turn off only to tune with plain water and no puck. |
| Tare scale | Tares the Bluetooth scale (it also tares itself when each shot starts). |

## What happens during a shot

1. **Flow above 1.5 ml/s for half a second:** the badge shows PREINFUSION, the pump stays at 100%, and the scale tares.
2. **Through the preinfusion hold,** the shot can't end even if the board pauses the pump (it does near the end of preinfusion).
3. **After the hold,** the pump stays at 100% until pressure proves there's a puck: above 4 bar, or the board's full-power flow surge (above 2.5 ml/s) followed by at least 2 bar. Then the badge shows **SHOT** and your profile takes over.
4. **No puck within 5 s:** the pump stays at 100% and the event is labelled HOT WATER (no preinfusion dip), STEAM (flow never surged and the temperature is high) or FLUSH. These aren't saved to history.
5. **The shot ends** after 2 s without flow, and espresso shots are saved to history.

For reference, steam on the original machine was steady at about 1-1.6 ml/s, 1.5-2.7 bar and 133 °C, and never surged.

## Tuning tips

- Tune with a **pressurized basket** first: repeatable back-pressure without wasting coffee.
- **Flow swings above and below the target:** lower Kp, then Ki. **Slow to reach the target or sits just off it:** raise Ki.
- **The controller can only remove power.** If the pump sits at 100% and pressure stays below target, the puck is too permeable: grind finer, until a full-power shot would overshoot your target.
- A flow limit that's too low (e.g. 2 ml/s) fights the normal fill surge after preinfusion. About 3 ml/s works well.

## Shot history

Every espresso shot is saved on the controller (up to 1,000; the oldest are removed after that). In **Shot history**:

- Each row shows date, mode / profile, dose → yield (ratio), time and peak pressure.
- **Tap a shot** to see its graph.
- **Compare live** overlays it faintly on the main graph, so your next shot runs against it. Tap *clear* to remove it.
- **CSV** downloads the data (columns `t, flow, p, w, power, tf, tp`).
- **Delete** removes it.

Dates come from the internet over Wi-Fi. In the fallback access-point mode, shots are numbered instead.
