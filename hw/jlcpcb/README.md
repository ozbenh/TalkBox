# JLCPCB order files (TalkBox hat 0.8, ordered 2026-12-16)

Made from `../talkbox.kicad_pcb` (live board: DRC 0 errors, 0 warnings, 0 unconnected, with the
reviewed exclusions in `../talkbox.kicad_pro`) and `../talkbox.kicad_sch` with Konnect's
`export_manufacturing_package` (fab_house jlcpcb; BOM fields Value, Reference, Footprint, LCSC
as Comment, Designator, Footprint, LCSC Part #; grouped by Value, Footprint, LCSC; front side;
Gerber layers F/B Cu, Paste, SilkS, Mask and Edge.Cuts).

| File | What |
|---|---|
| `talkbox-gerbers.zip` | Upload for the PCB: the contents of `gerbers/` |
| `gerbers/` | F/B copper, mask, paste, silkscreen, Edge.Cuts; PTH and NPTH Excellon drills; job file |
| `BOM-talkbox.csv` | Assembly BOM: Comment, Designator, Footprint, LCSC Part # (30 lines, 66 parts) |
| `CPL-talkbox.csv` | Placement: Designator, Mid X, Mid Y, Layer, Rotation (mm, top side, 66 parts) |
| `filter.py` | Turns the export into the BOM and CPL above |
| `cpl-corrections.csv` | Rotation offsets per footprint that `filter.py` adds |

Board: 2 layers, 93.5 x 63 mm, all parts on the top side. The antenna notch (14 x 9 mm, open to
the front edge) is part of the outline; every outline corner is rounded to 1 mm.

Assembly is SMD only. Left out of the BOM and CPL, bought separately and fitted by hand: J1, J2
(Mini-DIN-4), J3 (Mini-DIN-8), J9, J14 (USB-A), J4, J6, J8 (headers) and U1 (the Pico, soldered
flat by its castellations or through its holes). J5 is DNF. Holes and fiducials are board
features, not parts. U6 (INA226) and C11 are in the schematic's BOM now (in 0.7 they were added
by hand).

To make the files again:

1. Export with `export_manufacturing_package` as above into a new, empty folder under
   `/var/tmp`. Its "BOM/CPL designators do not match" warning lists only the holes and
   fiducials, which have no BOM line.
2. `./filter.py <that folder>` writes `BOM-talkbox.csv` and `CPL-talkbox.csv` here.
3. Replace `gerbers/` with the export's and zip its contents into `talkbox-gerbers.zip`.

Rotations: the CPL is KiCad's, with Konnect's own correction for SOIC-8 (U2, U3: +270), then
the offsets in `cpl-corrections.csv`, added by footprint. The offsets come from the 0.7 order's
placement preview (2026-11-27), where every part was checked: the 0.7 corrections were
absolute rotations, and each offset is that rotation minus the part's KiCad rotation on 0.7.
They depend on JLCPCB's model of the part, so a new part on one of these footprints needs its
own check. 0.8 result (KiCad -> CPL): Q1-Q4 0 -> 180, D5 0 -> 180, D6 180 -> 0,
U4 180 -> 0, U5 0 -> 270, U6 270 -> 180, U7 and U8 90 -> 0, SW2 270 -> 180.

Checked in JLCPCB's placement preview for 0.8 (2026-12-16): every part's pin 1, polarity
band and position matched, so the offsets above held for all of them.

Order options used for 0.8 (2026-12-16):

- PCB: 1 design, single PCB (no panel, no edge rails: SW1's actuator reaches 0.04 mm past the
  right edge, so a rail must never go there), 1.6 mm, FR4 TG135, green mask, white silkscreen,
  lead-free HASL (ENIG was too expensive), 1 oz, tented vias, min via 0.3 mm (0.4/0.45), outline
  +-0.2 mm, mark removed, flying probe, no castellated holes.
- Assembly: Economic, top side, 5 of 5 boards, tooling holes by JLCPCB, confirm parts
  placement yes, parts by customer, high-temperature (lead-free) paste, nitrogen reflow, no
  baking, cleaning, coating, photo confirmation or tests.
- JLCPCB's DFM, all accepted: THT to SMD under ~2 mm (the Pico's pins count as THT; every
  case is a hand-fitted part or a screw hole), silkscreen to pad and hole (cosmetic), the
  fiducials' ring, SW1 at the board edge, and "pin inner edge" on D4, D7, D8, D10 (SOD-323F),
  F1 and C6 (lead ends on the pad's inner edge).

Upload into a new JLCPCB project each time: a project reused after clicking rotate in its
preview kept the old pictures (seen on 0.7: Q1-Q4 unchanged, SW2 drawn over the Pico).
