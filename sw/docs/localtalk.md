# LocalTalk in TalkBox

DRAFT. This document explains LocalTalk to a reader who doesn't know it, from the packets down to the wire, and then how TalkBox's code receives and sends it: the PIO programs (`src/net/localtalk/rx.pio`, `tx.pio`), the receiver (`rx.cpp`), the sender (`tx.cpp`) and the frame decoder and encoder (`frame.cpp`). A later version will go up the stack: DDP and the protocols above it.

Section 1 gives the big picture, and sections 2 to 5 the line: the hardware, how bits go on the wire, and how frames wrap packets. Sections 6 to 9 follow a frame through TalkBox's receive code, and section 10 through its send code.

The diagrams run with time going right. They draw the line high or low as TalkBox's receivers read it, with a `|` where it changes. They are not to scale unless they say so.

```
____         ________
    |_______|
    ^       ^
    a fall  a rise
```

## 1. LocalTalk in brief

LocalTalk is the network Apple built into every Mac's serial port, and into its printers. The machines on it, the **nodes**, share one cable: one node talks at a time, every node hears everything, and each one keeps what goes to it. There is no hub and no master.

What travels on it, from the top down:

| Level | What it is | Where |
|---|---|---|
| DDP and above | AppleTalk's datagrams, name lookups (NBP), routing (RTMP) | later |
| LLAP | LocalTalk's link access protocol: node IDs, packets, and the dialogs that carry them | this section |
| Framing | SDLC: flags around each packet, a checksum | section 5 |
| Coding | FM0: how each bit goes on the wire | section 3 |

### Node IDs

Each node has an 8-bit **node ID**, which Inside AppleTalk splits into ranges:

| ID | Meaning |
|---|---|
| 0 | nobody may use it |
| 1 to 127 | a user node, such as a Mac |
| 128 to 254 | a server node, such as a printer or a file server |
| 255 | broadcast: every node takes the packet |

No server hands IDs out: each node picks its own at startup, at random, and asks the network whether another node has it already (the ENQ dialog, below).

### Packets

LLAP calls what one node sends to another a **packet**. Every packet starts with a 3-byte header:

```
+----------+----------+----------+-----------------------+
| dst node | src node |   type   |  data (data packets)  |
+----------+----------+----------+-----------------------+
   byte 0     byte 1     byte 2     bytes 3 and on
```

The type byte tells the two kinds of packet apart:

- **A data packet**, type 1 to 127, carries data for a higher level: DDP uses type 1 (short header) and type 2 (long header). Its data takes 2 to 600 bytes, and its first two bytes hold its length, so a data packet takes 5 to 603 bytes.
- **A control packet**, type 0x80 and up, carries no data: it is just its 3 bytes. LLAP uses four of them to run its dialogs:

| Type | Name | Meaning |
|---|---|---|
| 0x81 | ENQ, enquiry | "Does any node own node ID N?" Its destination and source are both N. |
| 0x82 | ACK, acknowledge | "Yes, I own N." It answers an ENQ. |
| 0x84 | RTS, request to send | "Node X, I have a data packet for you." |
| 0x85 | CTS, clear to send | "Go ahead." It answers an RTS. |

Here RTS and CTS are packets, not the handshake wires of an RS-232 port: LocalTalk uses no wires but its two data pairs. `llap.h` has the types.

On the line, each packet travels in a **frame**: flags before and after it, and a 2-byte checksum, the FCS, after its last byte (section 5). TalkBox's `Frame` structure holds a packet and its FCS.

### Dialogs

A node can't hear a collision while it sends: its own driver covers the line. So LLAP avoids collisions instead, with dialogs:

- **Choosing a node ID.** The new node picks an ID N and sends ENQs for N, several times. Inside AppleTalk's sample code sends 20 sets for a user node and 120 for a server, and each set is a whole send, up to 32 ENQs when nothing answers: about a second in all for a user node. If a node owns N already, it answers each ENQ with an ACK, and the new node picks another N. If nothing answers, the new node keeps N.
- **A directed packet**, to one node. The sender waits for the line to be quiet, sends an RTS to the destination, and waits for its CTS. Only then does it send the data packet. A collision happens on the short RTS: no CTS comes back, and the sender tries again later. And a receiver that has no room for the packet doesn't answer, so the sender tries again later too.
- **A broadcast packet**, to node 255. The sender sends an RTS to 255, which nobody answers, then listens for one IFG (200 us). If the line stays quiet, it sends the data packet. If another node starts sending, the sender counts a collision and starts again.

A directed packet from node A to node B:

```
 Node A:  ..quiet: IDG + random..[RTS to B]               [data to B]
 Node B:                                    [CTS to A]
                                         IFG           IFG
```

Two times rule the dialogs:

- **The inter-dialog gap (IDG)**, at least 400 us: a node waits for the line to be quiet this long, plus a random number of 100 us slots, before it starts a dialog.
- **The inter-frame gap (IFG)**, at most 200 us: within a dialog, each frame must follow the one before within this time. Inside AppleTalk counts it from the end of the frame before to the end of the next frame's destination byte.

200 us is short: TalkBox can't wait for its poll loop to answer an RTS or an ENQ. Its answers start from the receive interrupt (section 8).

## 2. The hardware

- **The Mac's serial port** carries LocalTalk on two differential pairs, RS-422 style: the Mac drives one of them (its TxD) and listens to the other (its RxD). The Mac's serial chip, the Z8530 SCC, does the framing and the coding in hardware.
- **TalkBox's connector**, J3, has the same two pairs: pair A on pins 3 and 6, pair B on pins 5 and 8. Which of them the Mac drives depends on the cable: with a crossed cable, the Mac's TxD arrives on pair B. So TalkBox listens to both pairs, finds out which one the Mac drives, and only ever drives the other one.
- **A driver** puts a level on a pair. A node turns its driver on only while it sends, and off again after. **A receiver** reads a pair's level. When no driver is on, the receiver reads high: that is its fail-safe level. So **an idle line reads high**.
- **The pins**: the receivers of pairs A and B on LT_RXA and LT_RXB; the sender's data on LT_TXD, and the drivers' enables for pairs A and B on LT_TXEN_A and LT_TXEN_B, the two GPIOs right after LT_TXD. Their numbers depend on the board (src/hw_rev_map.cpp): GPIO 3, 4, 0, 1, 2 on 0.7, GPIO 9, 10, 11, 12, 13 on 0.8. SW2 switches the terminators on both pairs.

TalkBox has no SCC: its RP2040 or RP2350 does the coding and the framing itself, with its PIO for the timing (sections 6 and 10).

## 3. Bits on the line: FM0

LocalTalk runs at 230.4 kbit/s, so a bit takes 4.34 us. This document calls that time a **cell**.

LocalTalk codes the bits with **FM0**, or bi-phase space:

- the line changes at the start of every cell;
- in a 0, it changes again in the middle of the cell;
- in a 1, it doesn't.

Here are the bits 1 0 1 1 0 0 1, after an idle line. A `^` marks the start of each cell:

```
  idle     1       0       1       1       0       0       1
________         ___     _______         ___     ___     _______
        |_______|   |___|       |_______|   |___|   |___|   |___
        ^       ^       ^       ^       ^       ^       ^
```

Three things follow from this:

- **The level means nothing, only the changes do.** A 1 can be high or low: it is a cell without a change in its middle. So if a pair's two wires change places, the receiver still reads the same bits.
- **The line carries its own clock.** A sender changes the line at least once every cell, so a receiver finds the start of each cell from the changes, and needs no clock of its own beyond the rough rate.
- **The finest detail is half a cell**: a 0's middle change. A sender that can set the line every half cell can put out any FM0 waveform; TalkBox's sender does just that (section 10).

A sender starts from the idle level, high, so its first change is always a fall.

## 4. The end of a transmission: the missing clock

The changes at the start of each cell are **the clock**: as long as a node sends, one comes every 4.34 us, at the expected time.

When the sender is done, it turns its driver off. The line goes back to high, and stays there. A receiver that waits for the next cell's change doesn't get it: Inside AppleTalk calls that **a missing clock**, "the detection and then the absence of a clocking signal on the line". The Mac's SCC reports it in its status (the "one clock missing" and "two clocks missing" bits of RR10).

A missing clock is how every receiver knows that a transmission has ended. TalkBox's receiver waits for the next change until about half a cell past the time it is due, 1.5 cells after the last change, then gives up: the line is quiet.

Below, the last bit ends high, and the driver goes off. `o` is where TalkBox's receiver reads the line in the last cell (section 7), `x` where the next change should come, and `!` where the receiver gives up, about 6.5 us after the last change:

```
  idle     1       0       1
________         ___     _______________________________
        |_______|   |___|
                              o x   !
```

If the last bit ends low, the line rises when the driver goes off, and the receiver takes that rise for one more cell's start (`r`). It reads one more 1, which the diagram shows as `(1)`, then misses the next change and gives up. That extra 1 is harmless: a transmission always ends with a run of 1s anyway (section 5).

```
  idle     1       0       1       1      (1)
________         ___     _______         _______________________
        |_______|   |___|       |_______|
                                      o r     o x   !
```

**A burst**, in TalkBox's code, is all the activity on a pair from a first change after a quiet line to the next missing clock. A transmission is usually one burst, or two with a sync pulse (next section).

## 5. A frame on the line

LocalTalk frames are SDLC frames, as most serial chips of the time could send and receive them. One transmission carries one frame, from the driver on to the driver off:

```
 driver on                                                               driver off
 | sync | quiet | 1s | flag | flag | dst | src | type | data... | FCS | flag | 12-18 1s |
 |<--- optional --->|<- preamble ->|<-------- the packet ------->|     |<-- trailer -->|
```

1. **A sync pulse**, before an RTS or an ENQ; Inside AppleTalk allows it before any frame. The sender turns its driver on for at least a cell, then off for more than two. Every receiver sees a clock appear, then a missing clock, and so knows at once that someone is about to send: much sooner than it could from the flags. LLAP uses that to sense the line busy before it sends. To TalkBox's receiver, the pulse is a burst of its own, short and with no data; TalkBox's log counts it as a "lone edge".
2. **Some 1s**, before the flags: TalkBox sends four, so that the Mac's SCC can lock onto the clock.
3. **The preamble**: flags, at least two. TalkBox sends three.
4. **The packet** (section 1), then its FCS, two bytes. Every byte goes out lowest bit first. Inside AppleTalk doesn't say so, but it is the SDLC convention, what the Mac's SCC does, and the only order in which the FCS comes out right.
5. **The trailer**: a flag, which ends the frame, then **the abort sequence**, 12 to 18 1s in Inside AppleTalk, which makes every receiver drop out of the frame. TalkBox sends 15.

Nothing in the frame says how long the packet is, or which kind it is: the receiver finds its end at the closing flag, and reads its kind from the type byte.

The start of a dialog, to scale, from an idle line: the sync pulse, the quiet after it, then the driver on again at the idle level for a cell (`i`), the four 1s, and a flag:

```
____         _______________     ___     ___   _     ___     ___     ___   _
    |_______|               |___|   |___|   |_| |___|   |___|   |___|   |_|
    |<-sync>|<- quiet ->| i |<-- four 1s -->|<----------- a flag ---------->|
```

### Flags, stuffing and aborts

**A flag** is the byte 0x7e, the bits 0 1 1 1 1 1 1 0: six 1s between two 0s. SDLC lets two flags in a row share a 0, and a flag doesn't need to start on a byte boundary of anything. TalkBox's decoder accepts both; TalkBox's sender sends whole flags.

**Bit stuffing** keeps the packet's own bits from ever looking like a flag: inside a frame, after five 1s in a row, the sender adds a 0. The receiver drops a 0 that comes after five 1s. So six 1s in a row only ever come from a flag.

For example, the data byte 0x7e, the same byte as a flag, goes out with an extra 0, which the diagram shows as `[0]`, and stops looking like one:

```
a flag:            0 1 1 1 1 1 1 0
the byte 0x7e:     0 1 1 1 1 1 [0] 1 0
```

**An abort** is seven 1s in a row or more. It cuts the frame under way, if any. The abort sequence at the end of a transmission is one, after the closing flag.

The receiver's three rules, after a run of 1s:

| Then           | It means                          |
|----------------|-----------------------------------|
| 0 after five 1s | a stuffed bit: drop it           |
| 0 after six 1s  | a flag                           |
| a seventh 1     | an abort                         |

### The FCS

The frame check sequence is CRC-16/X-25: the CCITT polynomial in its bit-reversed form, 0x8408, starting from 0xffff. The sender computes it over the packet, inverts it, and sends its low byte first. The receiver runs the same CRC over the packet and the FCS together, and doesn't invert the result: a good frame always leaves 0xf0b8.

Inside AppleTalk (appendix B) describes the same CRC in the polynomial's own bit order, x15 first: there, the FCS goes out high bit first, and a good frame leaves 0001110100001111. Those are the same bits as low byte first, lowest bit first, and 0xf0b8, read the other way round.

### An example: an ENQ

A Mac that wants node ID 110 (0x6e) sends ENQs for it (section 1): destination 0x6e, source 0x6e, type 0x81. Its FCS is 0xb95e, so the frame carries the bytes `6e 6e 81 5e b9`. On the line, each byte lowest bit first, between two flags:

```
flag      6e        6e        81        5e        b9        flag
01111110  01110110  01110110  10000001  01111010  10011101  01111110
```

No byte has five 1s in a row, so this frame needs no stuffing. If node 110 is taken, its owner answers with an ACK, `6e 6e 82` and its FCS, within 200 us.

## 6. Receiving: who does what

The receive side has four stages. The first runs in the PIO, at the line's pace; the second in the CPU's receive interrupt; the last two in the poll loop:

```
 the line ──► lt_rx (PIO) ──► FIFO ──► Rx interrupt (CPU) ──► ring ──► Decoder (CPU) ──► Log, Test
              rx.pio        8 words    rx.cpp          4096 entries    frame.cpp
```

| Stage | Runs | Does | Doesn't |
|---|---|---|---|
| `lt_rx`, `rx.pio` | in a PIO state machine, one per pair | follows the line's changes; reads the level once a cell; pushes the levels, 8 cells a word, and a marker word at each burst's start and end | decode anything: it doesn't know 0s from 1s |
| `Rx`, `rx.cpp` | in the receive interrupt | turns the levels into bits (FM0); stamps the markers with the time; puts each entry in the ring, and gives it to the listener | find flags or bytes: its "bytes" are any 8 bits in a row |
| `Decoder`, `frame.cpp` | in the poll loop | finds flags, drops stuffed bits, finds aborts, cuts the bits into frames, checks the FCS | answer: it runs too late for that |
| `Log`, `Test` | in the poll loop | print the frames; use them | |

The rest of the receive side is the **listener**, the send test's `TestRun`, which runs in the interrupt and answers in time (section 8).

### One example through all of it

A Mac's frame starts with four 1s, then a flag, 0 1 1 1 1 1 1 0. Here are its first 8 cells, 1 1 1 1 0 1 1 1, as they go through each stage.

**On the line**, after the idle level:

```
  idle     1       1       1       1       0       1       1       1
________         _______         _______     ___         _______
        |_______|       |_______|       |___|   |_______|       |_______
              o       o       o       o       o       o       o       o
           0       1       0       1       1       0       1       0
```

**lt_rx** reads the level at each `o`, 3/4 into each cell: 0 1 0 1 1 0 1 0 (1 for high). It shifts them into its ISR, and after the 8th, its autopush moves the ISR into the FIFO, the first level in bit 24: the word `0x5a000000`.

**The interrupt** compares each level with the one before it. The level before the first cell is high, the idle level. Where two levels in a row differ, the line changed once in between, at the cell's start: a 1. Where they are the same, it changed twice: a 0. That gives 1 1 1 1 0 1 1 1, and the entry holds them as the byte `0xef`, the first bit in bit 0.

**The decoder** takes those 8 bits one at a time: four 1s, a 0, three 1s. Three more 1s and a 0 in the next entry make them a flag.

## 7. Receiving: lt_rx

### The PIO in brief

The RP2040 and RP2350 each have PIO blocks: small processors, **state machines**, which run tiny programs (32 instructions a block) to drive or read pins with exact timing. What lt_rx uses:

- **A state machine runs on its own clock**, which a fractional divider derives from the system clock. It executes one instruction per cycle of that clock. An instruction can add a delay, `[n]`, of n more cycles.
- **`wait 1 pin 0`** stalls until a pin is high; **`jmp pin label`** jumps if a pin is high. lt_rx uses both on the receiver's pin.
- **`in pins, 1`** shifts the pin's level into the **ISR**, the input shift register. **Autopush** moves the ISR into the RX FIFO once it holds a set number of bits, here 8, and clears it.
- **The FIFO** holds words for the CPU, which reads them with `Pio::sm_get()`. A word is 32 bits.
- **X and Y** are two 32-bit scratch registers. **`jmp x--`** jumps while X isn't zero, and decrements it either way.

`rx.pio` holds the program, and `Rx::init_sm()` in `rx.cpp` sets the state machine up: its clock, its pins, its shift direction and autopush, and its FIFO.

### The clock: 32 cycles a cell

`Rx::init_sm()` sets the divider to run lt_rx at 32 cycles a cell: 230400 x 32 = 7.3728 MHz, a divider of about 16.95 from a 125 MHz system clock.

That clock only measures delays. lt_rx doesn't count cells with it: it waits for each change on the line, and **starts each cell's timing again from the change at its start**. So each cell has its own timing:

1. At a cell's start change, wait 3/4 of a cell, and read the level. At 3/4, the line has made any change in its middle (at 1/2), and not yet the next cell's start change (at 1).
2. Wait for the next change, the next cell's start. The level now is the level just before it, so the next change goes the other way: if the level is high, wait for a fall; if low, wait for a rise.
3. When the change comes, go back to 1. If it doesn't come by about 1.5 cells after the last one, give up: a missing clock (section 4).

In cycles, from a cell's start change:

```
cycle   0       8       16      24      32      40      48
        |-------|-------|-------|-------|-------|-------|
        the change      a 0's   read    the next        give up
                        middle  the     change          (the last
                        change  level   due             look at 46-49)
                                (22-25)
```

lt_rx sees the change 0 to 2 cycles after it happens, so it reads the level 22 to 25 cycles after the change.

The read lands between a 0's middle change, at 16, and the next cell's start, at 32: 8 cycles of margin, a quarter of a cell, on either side. And since every change starts the timing again, a sender whose rate differs from TalkBox's only shifts the read within one cell; the error never adds up from one cell to the next.

### The program

lt_rx has 12 instructions. Its wait loops take two instructions, `jmp pin` and `jmp x--`, so each turn takes 2 cycles, and the program sees a change 0 to 2 cycles after it happens.

```
fall_loop: jmp pin fall_high   The line is high, the next change a fall: still high?
           jmp cell            It fell: a cell starts.
fall_high: jmp x-- fall_loop   Count a turn; when X runs out, go on to quiet.
quiet:     in x, 32            No change in time, a missing clock: push the end
                               marker, ffffffff (X ran out), over the ISR.
idle:      wait 1 pin 0        Wait for the line to be high,
           wait 0 pin 0        then for it to fall: a burst starts.
           in y, 32            Push the start marker, 00000001 (Y holds 1).
cell:      set x, 11 [20]      A cell starts: wait to 3/4 of it, and set X for the
                               wait after (12 turns, 24 cycles).
           in pins, 1          Read the level into the ISR. Every 8th, the autopush
                               pushes a data word.
           jmp pin fall_loop   High: wait for a fall.
rise_loop: jmp pin cell        Low, the next change a rise: it rose, a cell starts.
           jmp x-- rise_loop   Count a turn; when X runs out, wrap to quiet.
```

- **What it waits for.** In a burst, the next change, for 24 cycles at most after it read the level. If the change comes, a new cell starts at `cell`. If not, X runs out, the program pushes the end marker at `quiet`, and goes to wait at `idle` for the next burst: a high line, then a fall.
- **Which way it waits.** A high level waits in `fall_loop`, a low one in `rise_loop`, each with `jmp pin` on the receiver's pin.
- **Running out.** `jmp x--` decrements X even when it doesn't jump, so a wait that runs out leaves X at ffffffff, which is the end marker. The rise wait runs out into the wrap (the program's end, which jumps back to `quiet`), and the fall wait into the instruction after it: both land at `quiet`.
- **Where it starts.** `Rx::init_sm()` starts the program at `idle`, not at `quiet`, so that it doesn't push an end marker first.
- **Y.** Before it starts the state machine, `Rx::init_sm()` makes it execute `set y, 1` (`sm_exec()`): Y holds the start marker from then on.

### Starting and ending

When the line is quiet, the program waits for it to be high, then for a fall: the first change of a burst. It takes that change for a cell's start. If it was in fact the change in the middle of a 0, the timing is half a cell off; the next 1 puts it right, and a burst starts with 1s and flags, which have plenty of them.

### The words

The ISR shifts to the right: each `in pins, 1` puts the level in bit 31 and moves the others down. After 8 cells, the first cell's level sits in bit 24. There are three kinds of word:

```
a data word      bit 31 ......... 24   23 ................. 0
                  c7 c6 c5 c4 c3 c2 c1 c0   0 0 0 ... 0 0 0
                 (c0 is the level of the first of the 8 cells, 1 = high)

a start marker   00000001   the burst starts
an end marker    ffffffff   the line is quiet: a missing clock
```

The program shifts each marker in as a whole word, 32 bits at once: the start marker from Y, and the end marker from X, which its wait loop left at ffffffff. With 32 bits in, the autopush pushes it at once. So a marker replaces whatever the ISR held: at the end of a burst, that drops the cells of the unfinished word, up to 7. They are the trailing 1s. A data word always has zeros in bits 23-0, so it can never look like a marker.

The markers go into the FIFO with the data, in order, so the CPU always knows which bytes belong to which burst, however late it reads them.

### The FIFO

A state machine has two 4-word FIFOs, one each way. lt_rx only receives, so `Rx` joins its TX FIFO to its RX FIFO, which makes it 8 words deep. On a busy pair a word comes every 8 cells, 34.7 us, so the FIFO fills in about 280 us. If the interrupt doesn't drain it in time, the autopush stalls the program, which stops reading the line, loses the cells' timing, and garbles the rest of the burst. The `TODO` file has an idea to make this margin longer.

## 8. Receiving: the interrupt and the ring

`Rx::start()` loads lt_rx once and runs it on two state machines, one per pair, in PIO block 1 (ADB has block 0). The PIO raises its interrupt line 0 whenever either receiver's FIFO holds words, and `Rx::pio_irq()` runs: it drains both FIFOs, and `Rx::word()` turns each word into an **entry**:

- a start marker becomes a start entry, with the time in us. `Rx` also notes the level before the burst: high.
- an end marker becomes an end entry, with the time.
- a data word becomes a byte entry. `Rx::word()` compares each cell's level with the one before it, the last cell of the previous word or the high before a start, and gives a 1 where they differ (section 6 has an example). In code, with `levels` the word's bits 31-24 and `last` the level before them:

  ```
  bits = (levels ^ (levels << 1 | last)) & 0xff
  ```

  The byte holds the 8 bits in the order they came, the first in bit 0. They are raw bits: they include the flags and the stuffed bits, and don't line up with the packet's bytes.

An entry is 32 bits:

```
bits 31-30   the kind: byte, start or end
bit  29      the pair: 0 for A, 1 for B
bits 28-0    the 8 bits, or the low 29 bits of the 1 us timer
```

`Rx` gives each entry to the listener, if any, then puts it in the ring, a `Tdl::SharedFifo` of 4096 entries. The interrupt writes it and one reader, in the poll loop, reads it; when it is full, the interrupt drops the newest entry and counts it (`Rx::lost()`). `Rx::disable()` stops a pair's state machine for good, once TalkBox knows which pair the Mac drives.

### The listener

The listener, an `Rx::Listener`, gets each entry inside the interrupt, as `Rx` makes it: it is for what can't wait for the poll loop. The send test's `TestRun` is the only one. It doesn't decode frames: the test always knows the one frame it expects next, down to every byte (the Mac's ACK, its CTS, or its RTS), so it computes that frame's bits on the line beforehand, with its flags and stuffing (a `Pattern`, section 10). On each byte entry, the listener shifts the 8 bits into a 64-bit register and compares it with the pattern after each bit. When the burst ends after a match, it answers at once: the data packet after a CTS, a CTS after an RTS.

That only works for a test. A real LLAP must answer any node's RTS with a CTS back to that node, and tell an ENQ for its own ID from one for another's, so it will have to decode the frames in the interrupt.

## 9. Receiving: decoding frames

`Decoder::entry()` reads the entries, and keeps a state for each pair:

- a start entry begins a new burst;
- a byte entry feeds its 8 bits, one at a time, to `Decoder::bit()`;
- an end entry closes the burst, and hands it to the decoder's listener, a `Decoder::Listener`: `Log`, which prints it and passes it on to `Test`.

`Decoder::bit()` counts the 1s in a row, and applies the three rules of section 5. It adds every other bit to the current frame. When a flag ends, the bits since the last flag are a frame; but the decoder also collected the flag's first 0 and its five 1s before it knew they made a flag, so `Decoder::flag()` drops those last 6 bits. Then it checks the frame:

- `len`: whole bytes, with the FCS;
- `odd`: the bits weren't a whole number of bytes;
- `crc_ok`: the CRC over the frame leaves 0xf0b8.

Two flags with nothing between them make no frame: the decoder counts such flags until the first frame.

A burst (`Burst`) holds its pair, its start and end times, the gap since the pair's last burst, how many bits came, the flags before the first frame, the 1s at the end, whether an abort cut a frame, and up to 4 frames.

## 10. Sending

### Who does what

The send side works the other way round, but the CPU does almost all of its work before the time to send:

```
 packet ──► FrameWriter ──► bits ──► WaveWriter ──► waveform ──► Tx (CPU) ──► lt_tx (PIO) ──► the line
            frame.cpp                tx.cpp         words        tx.cpp       tx.pio
```

| Stage | Runs | Does |
|---|---|---|
| `FrameWriter`, `frame.cpp` | beforehand | writes a frame's bits, one per byte: 1s, flags, and the packet, which it follows with its FCS and stuffs |
| `WaveWriter`, `tx.cpp` | beforehand | turns the bits into a waveform: FM0, half a cell a sample, with the driver's enable |
| `Tx`, `tx.cpp` | when it is time, then in the send interrupt | puts the waveform's words in the FIFO, and keeps it full |
| `lt_tx`, `tx.pio` | in a PIO state machine | puts out a sample every half cell, at a steady pace |

### Samples

lt_tx doesn't know about bits, FM0 or flags. It plays a waveform, a **sample** every half cell (2.17 us): half a cell is FM0's finest detail (section 3). A sample is 3 bits, the three pins it drives:

- bit 0, the data (LT_TXD): 1 for high, as the receivers read it;
- bit 1, pair A's driver enable (LT_TXEN_A);
- bit 2, pair B's driver enable (LT_TXEN_B).

Here are the data bits of the samples for the bits 1 0 1, after a cell at the idle level, with the driver on all along:

```
  idle     1       0       1
________         ___     _______
        |_______|   |___|
 0   1   2   3   4   5   6   7      the sample
 1   1   0   0   1   0   1   1      its data bit
```

A word holds 10 samples, 30 bits, 21.7 us of line time, the first sample in bits 2-0:

```
bit   29 28 27  26 25 24  ...  5  4  3   2  1  0
       B  A  D   B  A  D  ...  B  A  D   B  A  D
      sample 9  sample 8      sample 1  sample 0, the first out
```

Why samples rather than bits: the waveform holds everything, the sync pulse, the driver on and off, the delay before an answer. The CPU builds it at leisure, before the time to send. Sending it then costs almost nothing, which matters for an answer, which has to start from the receive interrupt.

### The program

`Tx::start()` runs lt_tx at 8 cycles a cell, 4 a sample (1.8432 MHz). Unlike lt_rx, it follows no clock but its own, and never waits for anything: it puts out a sample every 4 cycles, forever.

```
pull ifempty noblock    If the OSR has put out its 30 bits, take the next word from
                        the FIFO; if the FIFO is empty, take X, which holds 0.
out pins, 3 [2]         Put out one sample on the three pins, and hold it 4 cycles
                        in all.
```

The OSR, the output shift register, holds the word that the program puts out, and shifts right, 3 bits at a time.

- **X.** Before it starts the state machine, `Tx::start()` makes it execute `set x, 0` (`sm_exec()`).
- **Between waveforms.** The FIFO is empty, so the program puts out X's zeros, 10 samples a word: all three pins low, so both drivers off. So if the CPU stops feeding it, for whatever reason, the drivers go off, and stay off.
- **Starting a waveform.** `Tx::send()` fills the FIFO, then restarts the state machine. The restart empties the OSR, so the next `pull` takes the waveform's first word at once, rather than after the rest of the zero word the program was putting out, up to 21.7 us.
- **During a waveform.** The program takes a word every 10 samples. The send interrupt, PIO interrupt line 1, keeps the FIFO full until the waveform's last word.
- **After it.** The FIFO runs empty, and the program goes back to X's zeros: the drivers go off at the end of the waveform's last word, whose unused samples are zeros already.

### Tx: starting and feeding

`Tx` joins the state machine's RX FIFO to its TX FIFO, which makes it 8 words deep, about 174 us. `Tx::send()` fills the FIFO and restarts the program, then the send interrupt refills it, until the waveform ends. `Tx::send()` does so little that it can run from the receive interrupt: that is how the send test answers in time.

If the send interrupt comes too late, the FIFO has run dry: the program has put out X, and the drivers are already off. The rest of the waveform would only be a piece of a frame, so `Tx::feed()` stops there, and counts it (`Tx::starved()`).

### The pads

lt_tx drives all three pins, but `Tx::start()` doesn't give their pads to the PIO. `Tx::give_pads()` gives it the data pad and one pair's enable, once the send test knows which pair the Mac drives. The other pair's enable never reaches the PIO, so TalkBox can't drive the Mac's own TxD pair, whatever the waveform says.

### Writing a waveform

`WaveWriter::fm0()` turns bits into samples, for one pair:

- first, a cell at the idle level, high, with the driver on: the driver comes on at the level the line already has, so the first change the receivers see is the first cell's start;
- then, for each bit, two samples: the first changes the level, the second changes it again for a 0.

`WaveWriter::sample()` adds a sample of its own, for the parts that aren't FM0: a sync pulse (the driver on and the data low, then the driver off), or a delay with the driver off. The words past the waveform's end hold zeros: the driver off.

The send test builds its waveforms this way (`build_wave()` in `test.cpp`):

- a dialog's first frame, an ENQ or an RTS: a sync pulse (2 cells on, 3 off), then the frame;
- an answer, a CTS or the data packet: 8 samples, 17.4 us, with the driver off, then the frame. TalkBox's receiver needs about 6.5 us to see the Mac's missing clock, and the Mac's receiver needs some time after its driver goes off before it listens.

and the frame itself: one cell at the idle level, four 1s, three flags, the packet and its FCS, a flag, and 15 1s.

### Patterns

A `Pattern` holds the bits of one control frame as they go on the line: a flag, the three header bytes and the FCS with their stuffing, and a flag, at most 64 bits. `Pattern::set()` builds it with a `FrameWriter`, and the send test's listener compares the bits it receives with it (section 8).

## 11. The numbers

| What                                   | Value                         |
|----------------------------------------|-------------------------------|
| Bit rate                               | 230.4 kbit/s                  |
| A cell                                 | 4.34 us                       |
| A packet                               | 3 to 603 bytes, with the header |
| Inter-dialog gap (IDG)                 | 400 us at least, plus 100 us slots |
| Inter-frame gap (IFG)                  | 200 us at most                |
| `lt_rx` clock                          | 32 cycles a cell, 7.3728 MHz  |
| `lt_rx` reads a cell at                | 22 to 25 cycles, about 3/4    |
| `lt_rx` gives up (missing clock)       | about 48 cycles, 1.5 cells, 6.5 us |
| A receive word                         | 8 cells, 34.7 us              |
| Receive FIFO                           | 8 words, about 280 us         |
| The ring                               | 4096 entries                  |
| The timer in an entry                  | 29 bits of us, wraps in 536 s |
| `lt_tx` clock                          | 8 cycles a cell, 1.8432 MHz   |
| A sample                               | half a cell, 2.17 us          |
| A send word                            | 10 samples, 21.7 us           |
| Send FIFO                              | 8 words, about 174 us         |
