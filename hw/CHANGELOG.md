# TalkBox hat: changelog

## After 0.8, to do

- U1's castellated GND pads (3, 8, 13, 18, 23, 28, 38) need thermal reliefs (2026-12-23, the
  user on the 0.8 board): they are hard to solder. The GND pour has reliefs for through-hole
  pads only, so these SMD pads join it solid. Set U1's own zone connection to thermal reliefs
  and leave the pour's setting alone, so the other SMD pads stay solid. Then check DRC for
  starved thermals, pin 38 above all (its through-hole pad already is), and that the left
  strip keeps a good ground through pins 13 and 28.
- U4 is a little too close to J9 for some USB-A connectors (2026-12-23, the user on the 0.8
  board): the one from Mouser fits, but the plastic at its back touches U4's body, not its pins,
  so it is harmless; a cheaper one from Jaycar is well clear. J9's footprint,
  `USB_A_Connfly_DS1095`, ends at y 64.0; U4's body starts at y 64.8. Move U4 back a little if
  the layout allows.

## 0.8 (ordered from JLCPCB 2026-12-16)

Since 0.7: the board is shrunk and re-laid out from scratch (2026-12-04 to 12-08).

Board:

- 93.5 x 63 mm instead of 100 x 100 mm, still 2 layers with every assembled part on the top
  side. GND pour on both sides, with stitching vias.
- The Pico sits at the left, with its USB end on the back edge (y 50) and its antenna end on
  the front edge (y 101).
- U1 uses `Module:RaspberryPi_Pico_Common_Unspecified`: castellated SMD pads as well as the
  through-holes, so the Pico can be soldered flat on the board or on headers (0.7 had
  `RaspberryPi_Pico_Common_THT`).
- Antenna: a 14 x 9 mm notch under the antenna, open to the board edge, as the Pico 2 W
  datasheet's keep-out (section 2.2.1) asks; it replaces 0.7's closed cutout in the middle of
  the board. No top-layer copper and no vias between the Pico's pin rows (rule area "Pico
  underside"). No ground fill in the corner beside and below the antenna's end (rule area
  "Antenna corner", (74, 101) to (83.25, 113)); R29, R30 and D6 moved right for it.
- H9-H12, the 0.96" display module's standoffs, are M2 holes (2.2 mm drill, 4.2 mm pad,
  `talkbox:MountingHole_2.2mm_M2_Pad_D4.2mm`): the module's holes are much smaller than the
  3 mm ones 0.7 had. H5-H8, the 1.3" module's, stay 3 mm.
- Fiducials FID1-FID3 4.5 mm from the nearest board edge.
- DRC clean, with 19 reviewed exclusions in `talkbox.kicad_pro`: the Pico's silkscreen outline
  at the board edges, U1 and U5's library differences (comment and fab text sizes only), the
  starved thermals at H10 and U1 pin 38, and the GND link between U1 pins 13 and 28 (the left
  strip joins the rest of the ground only through the Pico's own GND pins).

GPIOs (the firmware needs a pin table per board, `sw/src/hw_rev_map.cpp`; it tells 0.8 from 0.7
by GP13 read with the pad's pull-up at boot: on 0.7 it is DBG_RX and reads high, on 0.8 it is
LT_TXEN_B, which R5 pulls down):

| GPIO | 0.7 | 0.8 |
|---|---|---|
| GP0, GP1 | LT_TXD, LT_TXEN_A | HOST_FLT, HOST_PWR |
| GP2, GP3 | LT_TXEN_B, LT_RXA | USB_DP, USB_DM (J9) |
| GP4, GP5 | LT_RXB, ADB_RX | DBG_TX, DBG_RX (UART1, J5) |
| GP6, GP7, GP8 | ADB_TX, PSW_RX, HOST_PWR | PSW_TX, ADB_TX, ADB_RX |
| GP9, GP10 | PSW_TX, BTN1 | LT_RXA, LT_RXB |
| GP11, GP12, GP13 | BTN2, BTN3, DBG_RX | LT_TXD, LT_TXEN_A, LT_TXEN_B |
| GP14, GP15 | USB_DP, USB_DM | LED1, LED2 (J4) |
| GP16, GP17 | USB2_DM, USB2_DP | I2C_SDA, I2C_SCL |
| GP18-GP21 | GP18, GP19 (J4), I2C_SDA, I2C_SCL | BTN1-BTN4 |
| GP22 | HOST_FLT | PSW_RX |
| GP26 | ADB_5V_SENSE | ADB_5V_SENSE |
| GP27, GP28 | BTN4, DBG_TX | USB2_DM, USB2_DP (J14) |

Parts:

- U6 (INA226) and its decoupler C11 are fitted (DNF in 0.7's schematic, added by hand to its
  JLCPCB BOM).
- Removed: the test points TP1-TP11, JP1, J10, J11, J13, SW3, D3, R18 and R19 (all DNF or
  test-only in 0.7).
- The 0805 resistors are 0603 (`R_0603_1608Metric`): R1-R3, R5, R7, R8, R10-R13, R20-R23,
  R31-R37, R39, R40 (the 1206 ones, R6, R9, R27-R30 and R38, stay). Their MPN and LCSC fields moved to
  UNI-ROYAL's 0603WAF parts, still JLCPCB basic (2026-12-16; until then they still named the
  0805 parts).
- SW2: PAIR_B- on pin 2 and TERM_B on pin 3 (swapped), which removes a crossing.
- `talkbox_mouser_bom.csv` follows: 0603 resistors, U6 and C11 fitted, the removed parts
  and the Pico's socket strips and jumper cap gone (2026-12-16).

## 0.7, changes before the first order (2026-11-27)

- D5, D6 (2026-11-27): ProTek PSM712-LF-T7 (LCSC C32677, JLCPCB basic) instead of the Bourns
  CDSOT23-SM712 (now its alternative): same pins, stand-off, breakdown, leakage and
  capacitance, 600 W instead of 400.
- C6 (2026-11-27): Lelon OVZ121M1DTR-0606 (LCSC C371973), 120 uF 20 V polymer, 25 mOhm,
  6.3 x 5.9 mm, as the Panasonic 16SVPC120M was out of stock at JLCPCB (Panasonic 20SVPF120M,
  same ratings, is the alternative). New footprint `talkbox:CP_Elec_8x6.9_6.3x5.9_Dual`, whose
  pads take a 6.3 mm or an 8 mm part, so the 16SVPC120M still fits.
- R37 (2026-11-27): 0805 with hand-solder pads instead of 1206, R31's part (LCSC C17621, JLCPCB
  basic): one extended part fewer.
- Sheet note: H9-H12 checked on the 0.96" module (was "from photos, to check").
- With these, the JLCPCB extended parts are 12 types: F1, C1, C6, U4, U5, U2/U3, D2/D9, D4,
  D7/D8/D10, SW1, SW2, U7/U8 (the fee is per part type).
- LCSC numbers for every assembled SMD part: U2/U3 C58890, U4 C129581, and Q1-Q4 C7420339,
  hongjiacheng's BSS138 (JLCPCB "preferred", no fee; onsemi's BSS138, C52895, is the alternative).
- Board: C6 and R37 on their new footprints (F8); R37 turned horizontal below the +3V3 track,
  which its 0805 pads no longer straddle, with a GND via beside pad 2.

## 0.7 (2026-11-26)

Since 0.6:


- A second USB host port (2026-11-26), for a keyboard and a mouse on separate sockets: J14,
  a second Connfly DS1095-BNR0, on GP17 (D+) and GP16 (D-), done in PIO by the same block as
  J9 (Pico-PIO-USB's second root port, D- on the pin before D+). Pins 21 and 22 are the
  Pico's nearest to J14, so the debug UART moved off them: UART0 TX to GP28, RX to GP13; and
  BTN4 moved from GP13 to GP27. J5 is now RX on pin 1, TX on pin 2 (was TX, RX). (J14 was first put on GP27/GP28, J4's former spare lines.)
  R12 and R13 are now its 22 ohm series resistors;
  R39 and R40 (8.2 k, 0805) its pull-downs. It shares HOST_VBUS, U4 and C6/C7 with J9.
  HOST_VBUS is named by labels at J9's feed and at J14.
- U7, U8 (2026-11-26): USBLC6-2SC6 ESD protection on D+, D- and VBUS at J9 and J14, in line
  between each socket and its pull-downs (LCSC C7519).
- J4 is 2 x 2 (Harwin M20-9980246): GP18 and GP19 through R10 and R11, each beside a ground;
  its +3V3 pin, GP27 and GP28 are gone.
- The USB host block's box reaches up to the top of the sheet, for J14.
- J12 (the DNF USB test header) removed, replaced by test pads: TP6, a ground pad beside
  TP4 and TP5 (J9's D+ and D-); and TP7 (D+), TP8 (D-), TP9 (GND) for J14, on the socket's
  side of R12 and R13.
- `talkbox_sch.py` is back in step with the schematic: C12, H5 to H12, SW1's project
  footprint, J12's GND on pin 2, J5 DNF and the title block (licence, `${HWREV}`) had been
  made in KiCad only. The Mouser BOM is regenerated (C12, J5 DNF were missing from it).
- Board (2026-11-26, updated live in KiCad): J12 removed (TP6 below TP5); J14 on the right edge above J9, with R12/R13, TP7/TP8, R39/R40 and TP9 beside
  it; J4 (2 x 2) at the top of the right edge with R10/R11 next to it; J5 on the back edge.
  HOST_VBUS goes to B.Cu at (68.98, 40.28) (board coordinates), on the diagonal to J9 and the
  branch to J14, so both ports' D+/D- stay on F.Cu from their series resistors to the sockets;
  port 2 comes up from B.Cu at x 67.5 and 68.8. DRC clean except the earlier starved thermals,
  silk-to-edge warnings and U5's library mismatch.
- Antenna cutout lengthened (2026-11-26): 14.5 x 14.2 mm, (42.5, 48.41) to (57.0, 62.61) in
  board coordinates, 1 mm corner radius; it now runs about 5 mm past the Pico's antenna end.
  The Pico 2 W datasheet (2.2.1) asks for a 14 x 9 mm cutout and nothing close to the antenna
  "in any dimension"; the Pico is not at a board edge, so the cutout stands in for one.
- R35 moved beside J13, at the +5 V end (2026-11-26, review), with R6 moved left to make room:
  +5V_HAT goes straight from J13 pin 2 to R35 on F.Cu and no longer runs under the Pico
  between pins 31/32 (GP26/GP27) and 10/11. The track under the Pico is now ADB_5V_SENSE,
  behind R35's 100 k, and lands on pin 31 from below; it crosses only the pin 10/11 gap.
- J6 (power key header) moved beside SW1 on the left edge (2026-11-26, review), with D7 next to
  it: J6.1 goes through D7's cathode to SW1's net, and D7's ground straight to J6.2 and a via, so
  every touch point (J6, SW1, SW3) meets D7 before the long track to Q3, Q4 and D4. Q3's branch
  joins the B.Cu trunk by a via at J6's old corner.
- D9, D10 (2026-11-26, review): PESD5V0L1UA on ADB_DATA and PESD12VS1UJ on ADB_PSW at J1, the
  same parts as D2 and D8 (which sit where J1's and J2's lines meet). D2 and TP1 swapped on the
  board, so D2's cathode is at the junction via and the sockets reach it before Q2.
- J9 and J14 moved 0.5 mm outward (2026-11-26, review): their fronts (12.99 mm from the pin row,
  DS1095 drawing) are now flush with the board edge, like the Mini-DINs, so a plug's overmold
  cannot meet the PCB first.
- HOST_VBUS drops to B.Cu through two 0.8 mm vias, (68.27, 39.57) and (68.98, 40.28) in board
  coordinates, instead of one (2026-11-26, review); D3's feed to them widened to 1.0 mm.
- C13 (2026-11-26, review): 10 uF ceramic (C7's part, LCSC C13585) at J14's VBUS pin. C6 (120 uF
  at J9) stays the only bulk capacitor, to keep the power-on inrush down. TALKBOX and the schematic
  note now say where C6 and C7 are: C7 at U4, C6 at J9.
- R31, R32 moved under C8 and U5 (2026-11-26, review): U5's PR1 node (7.5 k, a comparator input
  with no hysteresis) is now about 4 mm of F.Cu from pin 4 to both resistors, no vias (was 19 mm
  and two vias). U5's PICO_VBUS input (pin 3) now runs straight to C8 and the feed via; it had
  only reached them through a two-via detour. U5 and C8 then moved up (and U5 left) to clear the
  D1-A run under R32 and to let U5 pin 6 drop straight onto it; the PICO_VBUS feed via moved next
  to C8, C8's VBUS pad about 3.5 mm of 1 mm track from U5 pin 3.
- TP10 (+3V3) and TP11 (VSYS) (2026-11-26, review): test pads on the rails, at the board's upper
  left. HOST_VBUS is probed at C6's + pad.
- The generator no longer copies the library's ki_keywords and ki_fp_filters into placed symbols:
  the board's schematic-parity check flagged all 93 as fields missing from the footprints.
- The generator now keeps a library symbol's own properties when it merges it with the parent it
  extends (BSS138's ki_fp_filters was dropped): ERC is clean, the four BSS138 lib_symbol_mismatch
  warnings are gone.
- Fiducials FID1 to FID3 (2026-11-26, board only): 1 mm copper dots in 2 mm mask openings at
  (4, 9), (96, 9) and (3, 91) in board coordinates, three corners in an L, for assemblers or
  pick-and-place machines other than JLCPCB's (which put their own on the panel rails).
- Third review (2026-11-26) fixes on the board: U7's GND via beside its pin 2 (HOST_VBUS on B.Cu
  rerouted off it); the GND track between F1's pads removed (R37 from the pour, C11 by a via), so
  ADB_TX and PSW_TX clear F1's 5 V pad by 0.58 mm; PSW_BTN centred and necked to 0.2 mm between the
  Pico's pins 39 and 40; D1-A moved off +3V3; the GP19 via moved off HOST_VBUS; reference
  silkscreen of the new parts at 0.15 mm line width.
- U5's power paths widened past its 0.5 mm-pitch pads: VOUT/HOST_IN 1.0 mm to C5 and U4 (0.6 mm
  into U4's pin), VIN2 (D1-A) 0.8 mm, VIN1's join to the PICO_VBUS trunk 0.6 mm; the pad entries
  stay 0.24 mm. A second GND stitching via in each of the five larger pour islands that had one.
  D10 moved beside D9 and the USB tracks pulled back from the antenna cutout (1.2 mm or more).
- U7, U8 on the board beside J9 and J14, data lines straight through their pins; VBUS by a
  0.6 mm via to the B.Cu HOST_VBUS, GND by a via beside pin 2.

## 0.6 (2026-11-23)

Since A0.5 RC3:

- J12 (USB test header): GND moved to the middle, pin 2 (pin 1 D+, pin 3 D-), so D+ and D-
  run straight through it on the board;
- licence: the hardware (schematic, PCB, BOM) is CERN-OHL-S v2; the title block carries the
  copyright, the source location (github.com/ozbenh/TalkBox) and the licence's URL;
- SW1's footprint is a project copy, talkbox:SW_Push_1P1T-MP_NO_Horizontal_Alps_SKRTLAE010
  (2026-11-24): KiCad's, with the pads trimmed to keep 0.25 mm from the two guide holes (pin 1
  pads shortened 0.35 mm at the hole end, MP pads 0.12 mm). The board has a top-layer keep-out
  over Alps' "prohibited area of copper tracks" between the MP pads;
- C12 (2026-11-24): 10 uF (the C5/C7 part, Samsung CL31A106KBHNNNE, LCSC C13585) from +3V3 to
  GND right at J8's pins 1 and 2, a local reserve for the display module's current pulses (the
  Pico's regulator is ~100 mm of thin track away);
- H5 to H8 (2026-11-24): display module standoff holes, MountingHole_3.7mm_Pad (plated, 7.4 mm
  GND ring both sides), 1 mm larger than the module's ~2.8 mm holes for measuring tolerance; the
  washer goes underneath, nylon standoffs on top. Placed for the first module received (54 x
  32.4 mm, header along a long side): holes 48 mm apart, 1.4 mm and 27.8 mm below J8's pin row
  (26.4 mm top to bottom, by caliper and checked on photos). Verified 2026-11-24 on a 1:1 print of
  the board: the module's holes and header pins land on H5-H8 and J8.
  2026-11-25: H5-H8 changed to talkbox:MountingHole_3mm_Pad_D5mm (3.0 mm plated, 5.0 mm GND
  ring, no courtyard), since the positions proved accurate: the standoff sits on the ring with no
  top washer, and the smaller ring leaves room for a second module's holes;
- H9 to H12 (2026-11-25): standoff holes for the 0.96" 4-key module (44.5 x 27.6 mm), same
  footprint, at (80, 55.8), (120, 55.8), (80, 78.9), (120, 78.9): from two vendors' photos (holes
  ~40 mm apart, 0.8 and 23.9 mm below J8's pin row), to check on the real module. Tracks moved to
  keep non-GND copper >= 3.5 mm from every hole on top and >= 4 mm underneath (washer side):
  PICO_VBUS (bottom) to y 74, DBG_TX/DBG_RX (bottom) ~1.1 mm down-left, +3V3 to y 73.6, GP18 and
  GP19 to y 74.3 and 75.2; a GND stitching via moved.
  2026-11-27: checked on the real module: holes 2.4 mm (M2 hardware), ~39.9 x 23.1 mm centre to
  centre by caliper; on a 1:1 print the header and the four holes land on J8 and H9-H12. Its
  header is ~0.2 mm off centre between the holes, well within the play of M2 in the 3.0 mm holes.

## A0.5 RC3 (2026-11-23)

Since A0.4 RC2:


- Schematic only, no circuit change (56 nets as before): dashed boxes around the power, ADB,
  USB host port and LocalTalk blocks (the auto-placer keeps each box's parts together); the
  Pico, the 5 V sense parts and R10 to R13 moved right to keep the Pico's labels out of the
  ADB box; a few stubs and labels shortened to stay inside their boxes.

## A0.4 RC2 (2026-11-23)

Since A0.3 RC1:

- R37, 30k from ADB +5 V to ground: D1's leakage can no longer read as "Mac on" on USB
  power. 1206, easy to remove;
- D1 and D3: part chosen, JSCJ B5819W SL (LCSC C8598);
- test points TP1 to TP5 (ADB data, LT_RXA, LT_RXB, USB D+ and D-), and unpopulated test
  headers J10 (ADB), J11 (LocalTalk), J12 (USB), each with a ground;
- R38, a 0.1 ohm shunt in the hat's +5 V from ADB (J2's keyboard left out): J13 (DNF) across
  it for a meter in mV, and U6 (DNF), an INA226 current and power monitor on the I2C bus at
  0x40, with C11 (DNF). R35, R37 and F1 are after it, on +5V_HAT.
- footprints (2026-11-23, hw/FOOTPRINT-OPTIONS.md): every resistor and ceramic SMD, with LCSC
  numbers, all Basic: 0805, but 1206 for R27 to R30 (1/4 W at the serial plug); 100 nF and 1 uF
  0805 50 V X7R; 10 uF (C5, C7) 1206 50 V X5R;
- F1: Bourns MF-MSMF075/24-2, 750 mA hold, 1812 (was MF-R050, 500 mA, leaded): it carries a
  0.5 A USB device and the Pico;
- SW1: Alps SKRTLAE010, SMD, pushed from the side at a board edge (was a 6 mm through-hole
  button); SW3 (DNF), an Omron B3F-3152, 6 mm through hole, side push, in parallel, for a case
  whose button is its plunger.

Not tested: R37, R38, U6 haven't been on the breadboard. USB host port validated on the
breadboard (2026-11-23): a low-speed mouse and a full-speed stick, 8.2 k pull-downs.

## A0.3 RC1 (2026-11-22)

Since A0.2:

- switchable 120R LocalTalk terminators;
- mini-DIN shells to ground;
- reworked ADB ESD protection: 12 V diodes on the power key line, as a Mac II holds it
  near 7 V; 5 V on data.

Breadboard-tested on a Quadra 800: ADB, power key, +5 V sense, power from ADB,
LocalTalk receive, and send on one pair.

Not tested: ESD parts, polyfuse, USB host port and its power chips, send on the
second pair.
