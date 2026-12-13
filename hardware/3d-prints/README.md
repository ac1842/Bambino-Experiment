# 3D-printed parts

| File | What it is | Size (mm) |
|---|---|---|
| `screen-holder.stl` | Holds the 2.8" ILI9341 display on top of the Bambino | about 107 × 47 × 76 |
| `electrical-box.stl` | Enclosure for the controller (ESP32-S3, perfboard, dimmer) | about 81 × 165 × 63 |
| `back-panel-spacer.stl` | Spacer for the machine's back panel: the added pressure sensor otherwise stops the panel closing properly | about 119 × 14 × 203 |

## Notes

- The **screen holder** and **electrical box** are designed for **M3 brass heat-set inserts**. Press them in with a soldering iron before assembly.
- The electrical box holds mains wiring (the dimmer). Print it in a heat- and flame-resistant material, and keep the mains side physically separated from the low-voltage boards inside.
- Mount the display in the holder **before** wiring it, so the fragile flex ribbon between the glass and the display's PCB never moves.
- The spacer's 14 mm depth suited this build's tee, sensor and fittings. Check the clearance with your own parts.
