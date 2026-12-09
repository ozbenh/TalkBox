# JLCPCB order files (TalkBox hat, 0.7 + unreleased changes, 2026-11-27)

Made from `../talkbox.kicad_pcb` (live board, DRC 0 errors / 0 unconnected / parity 0) and
`../talkbox.kicad_sch` with Konnect's `export_manufacturing_package` (fab_house jlcpcb).

| File | What |
|---|---|
| `talkbox-gerbers.zip` | Upload for the PCB: the contents of `gerbers/` |
| `gerbers/` | F/B copper, mask, paste, silkscreen, Edge.Cuts; PTH and NPTH Excellon drills; job file |
| `BOM-talkbox.csv` | Assembly BOM: Comment, Designator, Footprint, LCSC Part # (30 lines, 66 parts) |
| `CPL-talkbox.csv` | Placement: Designator, Mid X, Mid Y, Layer, Rotation (mm, top side, 66 parts) |

Board: 2 layers, 100 x 100 mm, all parts on the top side.

Assembly is SMD only. Left out of the BOM and CPL, bought separately and fitted by hand: J1, J2
(Mini-DIN-4), J3 (Mini-DIN-8), J9, J14 (USB-A), J4, J6, J8 (headers), U1's socket strips. The
DNF parts (R18, R19, JP1, D3, J5, J10, J11, J13, SW3) are not fitted. U6 (INA226, LCSC
C49851, extended) and its decoupler C11 are DNF in the schematic but added by hand to this
BOM and CPL for the prototype (2026-11-27); positions from the live board's pad midpoints. Test points,
standoff holes and fiducials are board features, not parts.

The export's BOM and CPL were filtered to the parts above (the through-hole rows taken out of
both, the test points, holes and fiducials out of the CPL).

Rotations: the CPL is KiCad's, with Konnect's correction for SOIC-8 (U2, U3, -90 -> 180), then
the corrections in `cpl-corrections.csv` (U4, U5, SW2, Q1-Q4, D5, D6, U7, U8, U6), found in JLCPCB's
placement preview on 2026-11-27 and applied to `CPL-talkbox.csv` by hand. A new export starts
from KiCad's rotations again: re-apply that file (Designator -> absolute Rotation, degrees
counter-clockwise; 270 = 90 clockwise).

Checked right in the preview: U2, U3, C1, C6, D1, D2, D4, D7, D8, SW1, the resistors and
ceramic capacitors; with the corrected CPL, Q1-Q4, D5, D6, D9, D10, U4, U5, U7, U8, SW2, R12 and
R13. Every placed part has now been checked in the preview (2026-11-27), U6 and C11 included
(U6 was sideways at KiCad's 180, right at 90).

After the order, JLCPCB's engineering review marked U4 "modified by our engineering team"; their
new picture still has pin 1 (OUT, HOST_VBUS) bottom right, matching the board, so nothing changed
here (2026-11-27).

Upload into a new JLCPCB project each time: a project reused after clicking rotate in its
preview kept the old pictures (Q1-Q4 unchanged, SW2 drawn over the Pico).
