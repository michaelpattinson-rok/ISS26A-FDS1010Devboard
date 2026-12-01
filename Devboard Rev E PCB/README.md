# Devboard Rev E.1 PCB

Open [FDS1010_Budget_E.kicad_pro](FDS1010_Budget_E.kicad_pro) in KiCad 10. The board is 85 × 60 mm, 1.6 mm thick, with two copper layers and four 3.5 mm mounting holes. The project includes the [schematic](FDS1010_Budget_E.kicad_sch), [layout](FDS1010_Budget_E.kicad_pcb), symbols, 27 footprints and their 3D models.

## Build and wire it

Use the [assembly guide](../Docs/Assembly%20and%20Use.pdf) and [component guide](../Docs/Devboard%20E.1%20Component%20Guide.pdf) for placement and orientation. Seat components on top and solder the 71 joints underneath. Check the U1 notch and the diode bands. The assembly guide shows the earlier Signal Bench workflow. Use the [app guide](../Software/README.md) for recording.

| Connector | Pins in order |
| --- | --- |
| J1 | VMID to the FDS1010 anode, SUM to the cathode. Keep both leads off ground. |
| J2 | GND, 3V3, ADC. Use regulated 3.3 V. |
| J3 | GND, 3V3, VMID, CSA, GAIN, SHP. |
| J4 | Open for LOW gain. Fit the shunt for HIGH. |

Switch off power before changing wiring or the J4 jumper. On the original Pico W, connect J2 to physical pins 33 (AGND), 36 (3V3 OUT) and 31 (GP26/ADC0). On the Uno R4 Minima, connect J2.1 to GND, J2.2 to the Uno 3V3 output and J2.3 to A0. Use optional Pico GP27 and GP28 or Uno A1 for probes with the current firmware. Uno A2 and A3 serve the joystick. Declare the wiring in Diagnosis and sample one analog channel at a time. [Pico wiring](../Pico%20W%20to%20Devboard%20E.1%20Wiring.png) · [Uno wiring](../Arduino%20UNO%20R4%20Minima%20Devboard%20and%20microSD%20Wiring.png)

For the first power check, measure 3.3 V and about 1.65 V at J3.2 and J3.3 relative to J3.1. With a stable dark input, CSA, GAIN and SHP should sit near VMID. Start recording a known input at 100,000 samples/s and 1×. Check for pickup, leakage and clipping.

## Design and fabrication

The MCP6024 provides a buffered midpoint and a 100 MΩ / 10 pF charge amplifier. Postgain is 27.15 in LOW and 53.3 in HIGH, followed by a 499 µs shaper and a 1 kΩ / 1 nF ADC network with BAT85 clamps. E.1 keeps the Rev E circuit and shortens the C2 bypass path at U1.4. The saved KiCad checks show zero errors and three warnings for the intentional GUARD electrode. [Schematic PDF](../Docs/Schematic.pdf) · [Analog analysis](../Docs/Analysis/Analog%20Analysis.md) · [Verification records](../Docs/Verification/)

Use the [E.1 Gerbers and drills](../Manufacturing/FDS1010-Rev-E1-Budget-JLCPCB.zip) for the frozen design. The [DigiKey CSV](../Manufacturing/Complete%20DigiKey%20Order.csv) and [tab separated upload](../Manufacturing/UPLOAD%20TO%20DIGIKEY.txt) match: 22 part numbers and 65 pieces for two boards and one shared fixture. Prices are historical. Supplier upload and order details were outside the release checks. [Fabrication checksums](../Manufacturing/Release%20SHA256SUMS.txt) · [Finished hole review](../Docs/Analysis/Finished%20Hole%20Fit.md)

Use the [bare board STEP](../Docs/Board%20Models/Rev%20E.1%20Bare%20Board.step) for mounting dimensions and keep J2, J4 and the detector leads clear. The component bodies in the renders are illustrative. [Bare top](../Docs/Board%20Models/Renders/01%20Rev%20E%20Bare%20Top.png) · [Bare bottom](../Docs/Board%20Models/Renders/02%20Rev%20E%20Bare%20Bottom.png)

![Rev E.1 with components installed](../Docs/Board%20Models/Renders/Populated%20Rev%20E.1.png)
