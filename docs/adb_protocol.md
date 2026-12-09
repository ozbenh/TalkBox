# ADB in TalkBox

DRAFT. This document describes the Apple Desktop Bus as TalkBox sees it, and how TalkBox's ADB code plays devices on it.

The diagrams run with time going down. The wire is drawn in two columns, low on the left and high on the right, and the text on the right says who does what at that moment. They are not to scale.

```
        low  high
               |    The line is high.
          +----+    The line falls.
          |         The line is low.
          +----+    The line rises.
               |
```

## 1. Who's who

- **The line** is one wire, pulled up to 5 V. Anyone on the bus may pull it low; nobody drives it high. It is high when nobody pulls it.
- **The host** is the Mac's ADB controller. It starts every transaction.
- **A device** is a keyboard, a mouse, and so on. TalkBox plays several. A device only speaks when the host asks it to, apart from the SRQ (section 2).
- **rx, tx and srq** are TalkBox's three PIO state machines, all in one PIO block:
  - **rx, the receiver**, measures how long each level of the line lasts, and sends the CPU one word per level.
  - **tx, the transmitter**, sends a reply. It waits for the right moment, pulls the line low and lets it go for each bit, and checks that nobody else pulls it meanwhile.
  - **srq, the service request**, holds the line low at the end of a command, for a device that wants the host's attention.
- **A word** is 32 bits that rx or tx pushes into its FIFO for the CPU. rx's FIFO holds 8 words.
- **The ADB interrupt** comes whenever rx's FIFO or tx's FIFO holds a word. **The alarm** is a timer interrupt, at a time the engine sets.
- **The line driver** (`Adb::LineDriverPio`, adb_line_pio.cpp) is the C++ code that loads the three programs, takes the interrupts, and gives the engine a plain interface: a function called for each word, others to arm a reply, start or end an SRQ, and set the alarm.
- **The engine** (`Adb::Engine`, adb_engine.cpp) decodes what the words say happened on the line, works out each command, and answers for TalkBox's devices. It runs in the interrupts, called by the line driver.

## 2. ADB on the line

Every bit is a cell of about 100 us: a low, then a high. The low's length is the bit.

```
        low  high
               |
          +----+    A 1: low for about 35 us,
          |
          +----+    then high for about 65 us.
               |
               |
               |
          +----+    A 0: low for about 65 us,
          |
          |
          |
          +----+    then high for about 35 us.
               |
          +----+    The next bit cell.
          |
```

A transaction, as the host runs it:

```
        low  high
               |    Idle.
               |
          +----+    Attention: about 800 us.
          |
          |
         ...
          |
          |
          +----+    Sync: about 65 us.
               |
               |
          +----+    Command: 8 bit cells, the first bit first.
          |
          +----+
               |
              ...   7 more bit cells.
               |
          +----+    Stop bit: about 65 us.
          |
          |         SRQ: a device that wants service may hold
          |         the stop bit low, up to about 300 us in all.
          |
          +----+    Tlt: 140 to 260 us.
               |
               |
          +----+    Data: a start bit (a 1), 2 to 8 bytes, then a
          |         stop bit (a 0).
          +----+
               |
              ...   More bit cells.
               |
               |    Idle.
```

- The command names an address, 0 to 15, and what to do: Talk (the device at that address sends its data), Listen (the host sends data to it), Flush or SendReset (neither has data).
- A Talk to an address with no device, or to a device with nothing to say, has no data: after the stop bit, the line stays high.
- The SRQ tells the host that some device wants service. The host finds out which later, by asking each device in turn.

The host resets the bus by holding the line low for 3 ms or more. A line low for much longer (tens of ms) means the host is switched off.

## 3. From the wire to the engine

TalkBox's ADB has two halves: PIO state machines, which watch and drive the line in real time, and code on the CPU, which decides what to do.

There are three PIO state machines, all in one PIO block: rx, tx and srq. rx watches the line and tells the engine what it sees. tx and srq pull the line low when the engine tells them to: tx to send a reply, srq to hold the stop bit for an SRQ. Their programs, line by line, come in a later section.

The CPU code is split between a low-level line driver, which works closely with the PIO state machines and handles their interrupts; an engine, which implements the higher levels of the protocol (it interprets the commands, handles the devices' addresses, and so on); and the ADB device models (keyboard, mouse, and so on).

In the diagrams below, the engine is on the left and the state machine on the right. "Deadline" marks how long the engine has to do its part.

### rx, the receiver

The rx state machine counts down from a limit, once a microsecond, for as long as the line stays at the same level. When the level ends, rx pushes a word saying which level it counted and how much of the limit was left, then starts counting the new level. If the count runs out first, rx pushes a "still low" or "still high" word, and starts counting the same level again.

A word from rx:

- Bit 31 is the level counted: 1 for a high, 0 for a low.
- Bits 30 to 0 are what was left of the limit. The level's length is the limit less this, plus the 3 us or so that rx doesn't count. In a "still" word they are all ones.

The limits are 511 us for lows, and 511 us for highs during a transaction. With these limits, the only levels that come out as "still" words are those nothing in a transaction can be: an attention, a reset, the end of a transaction.

```
  engine                              rx

                                      Counts a level.

                                      The level ends.
  rx_word(): decodes the word.  <---  Pushes its word, and counts the
                                      next level.
  Deadline: rx's FIFO holds 8
  words, so the engine must read
  them within about 8 levels
  (400 us of bits), or rx drops
  the next ones.

                                      A low reaches 511 us.
  rx_word(): the first "still   <---  Pushes "still low", and counts
  low" of this low. Sets rx's         the same low again.
  high limit to 511 us.         --->  Highs are limited from the next
  Deadline: before the low            one on.
  ends, about 285 us for an
  attention.

                                      A high reaches 511 us.
  rx_word(): the transaction    <---  Pushes "still high", and stops
  is over.                            limiting highs.

                                      A low reaches 2056 us.
  rx_word(): the 4th "still     <---  Pushes "still low".
  low": a reset. Sets rx's low
  limit to 65535 us.            --->  Lows are limited to 65535 us
  Deadline: none (the next            from now on.
  "still low" is ignored).

                                      The reset's low ends.
  rx_word(): the reset is       <---  Pushes its word.
  over. Sets rx's low limit
  back to 511 us.               --->  Lows are limited to 511 us
  Deadline: before the next           again.
  low, the next attention.
```

### tx, the transmitter

The engine arms the tx state machine for each reply. It writes into tx's FIFO a first word, with Tlt and the number of bits to send, then one to three words with the bits themselves (a start bit, the data, a stop bit). Then it tells tx to go, by setting one of the PIO block's IRQ flags. tx then waits for the stop bit, waits Tlt, and sends the bits, watching the line all along. When it is done, it pushes one word into its own FIFO: all sent, or the bit at which another device was pulling the line too (a collision). After a collision, tx waits for the engine to stop it and clear its FIFO.

```
  engine                              tx

                                      Waits to be told to go.

  rx_word(): the command's last
  bit's low. A Talk to one of
  ours, with data to send.
  Writes the first word and the
  bits into tx's FIFO, and      --->  Takes the first word.
  tells tx to go.
  Deadline: before the stop bit
  rises, about 100 us after the
  last bit's low ended. If rx's
  FIFO already holds the stop
  bit's word, it is too late:
  the engine stops tx again.
                                      Waits for the stop bit's fall,
                                      then for its rise.
                                      Watches the line stay high for
                                      Tlt.
                                      Sends the bits, watching the
                                      line after each one.

  tx_result(): all sent. The    <---  Pushes "all sent", and waits to
  device's data is consumed.          be told to go again.

  or:

  tx_result(): a collision.     <---  Pushes the bit that collided,
  Stops tx and clears its       --->  and waits to be told to go.
  FIFO.
  Deadline: none, tx waits.
```

The line driver's handler reads rx's words before tx's, as they came first: the engine has seen the reply's bits on the line by the time it gets tx's word.

### srq, the service request

The engine starts the srq state machine when a device wants service, by enabling it. srq waits for the stop bit's fall, then pulls the line low and holds it. The engine stops it 300 us later, from the alarm, by disabling it and making it let go of the line. srq pushes nothing.

```
  engine                              srq

                                      Disabled.

  rx_word(): the command's last
  bit's low. One of ours wants
  service, and the command
  isn't to it. Enables srq.     --->  Waits for the stop bit's fall.
  Deadline: before the host
  lets go of the stop bit,
  about 100 us after the last
  bit's low ended.
                                      Sees the fall, and pulls the
                                      line low, about 1 us after it.
  rx_word(): bit 8's high,
  which ended at the stop
  bit's fall. Sets the alarm
  for 300 us later.

  alarm(): disables srq, and    --->  Lets go of the line.
  makes it let go of the line.
  Deadline: before the host
  gives up, about 390 us after
  the stop bit's fall, so the
  alarm may be up to about
  90 us late.
```

## 4. A Talk answered

The host asks TalkBox's keyboard, at address 2, for its register 0 (Talk R0, the command `2c`), and the keyboard has a key to send. Times are counted from the attention's start, and are about right. "Engine" is the engine, called by the line driver's handler in the ADB interrupt (section 3).

```
  time  low  high
  (us)         |    Idle.
               |
     0    +----+    Attention.
          |         rx pushes the word for the idle high.
          |         Engine: waiting for an attention, ignores it.
          |
   515    |         rx: the low reaches its limit. rx pushes
          |         "still low", and counts the low again.
          |         Engine: counts 515 us of this low, and tells
          |         rx to limit highs to 511 us.
          |
   800    +----+    Sync.
               |    rx pushes the attention's word, 285 us.
               |    Engine: 515 + 285 = 800 us, an attention.
               |
   865    +----+    Command, first bit.
          |         rx pushes the sync's word.
          |
          +----+    rx pushes the bit's low. Engine: a 1 or a 0.
               |
              ...   6 more bit cells.
               |
  1565    +----+    Command, last bit (a 0).
          |
          |
  1630    +----+    rx pushes the bit's low, 65 us.
               |    Engine: the command is complete, 2c, a Talk R0
               |    to the keyboard, which has a key waiting. It
               |    arms tx: it writes into tx's FIFO a first word
               |    (Tlt, and the number of bits to send), then a
               |    second word (the reply's bits: a start bit,
               |    the 2 bytes, a stop bit), and tells tx to go.
               |    tx: waits for the line to fall.
               |
  1665    +----+    Stop bit.
          |         rx pushes the word for the last bit's high.
          |         tx: sees the fall, waits for the line to rise.
          |
          |
  1730    +----+    Tlt, 200 us here (the engine chose it).
               |    rx pushes the stop bit's word.
               |    tx: sees the rise, and watches the line stay
               |    high for Tlt. If it falls, another device is
               |    answering: tx stops, and pushes a word saying
               |    so.
               |
  1930    +----+    Data, start bit (a 1): tx pulls the line.
          |
          +----+    tx lets go, and watches the line stay high to
               |    the cell's end. If it falls early, another
               |    device is sending too: tx stops, and pushes a
               |    word saying at which bit.
               |    rx pushes words for these levels as for any
               |    others. Engine: checks it sees them.
               |
              ...   17 more bit cells: the 2 bytes, the stop
               |    bit.
               |
  3695    +----+    Idle.
               |    tx pushes a word: all sent.
               |    Engine (tx_result()): marks the key as sent.
               |
  4210         |    rx: the high reaches its limit. rx pushes
               |    "still high", and removes its limit on highs.
               |    Engine: the transaction is over.
               |
               |    rx pushes nothing more until the next
               |    attention.
```

The engine's deadline is the stop bit's rise, at 1730 us. tx must be armed before it, or it would take the next fall for the stop bit. The engine has from 1630 us, so about 100 us.

## 5. An SRQ

The host talks to address 7, where TalkBox has no device, and TalkBox's keyboard has a key waiting, so it asks for service.

```
  time  low  high
  (us)         |    Attention, sync and command as in section 4:
               |    a Talk to address 7.
               |
  1565    +----+    Command, last bit (a 0).
          |
          |
  1630    +----+    rx pushes the bit's low.
               |    Engine: the command is complete, a Talk to 7,
               |    none of ours. The keyboard has a key waiting:
               |    the engine starts srq.
               |    srq: waits for the line to fall.
               |
  1665    +----+    Stop bit.
          |         srq: sees the fall, and pulls the line about
          |         1 us later.
          |         rx pushes the word for the last bit's high.
          |         Engine: sets the alarm for 300 us from now.
          |
  1730    |         The host lets go of the line, but srq holds it
          |         low. The host sees the SRQ.
          |
  1965    |         Alarm. Engine: stops srq, which lets go.
          +----+    Tlt.
               |    rx pushes the stop bit's word, 300 us.
               |
               |    A device at 7, if any, answers after Tlt. If
               |    none, the line stays high.
               |
  2480         |    rx: the high reaches its limit. rx pushes
               |    "still high", and removes its limit on highs.
               |    Engine: the transaction is over.
```

The engine's deadline is the moment the host lets go, at 1730 us: srq must be started by then. If it starts later, the line is high already, and srq waits for the next fall instead. The engine has from 1630 us, so about 100 us. The alarm must come before the host gives up waiting, about 390 us after the stop bit's fall, so it may be up to about 90 us late.

When the host talks to one of TalkBox's devices while another wants service, both happen. srq holds the stop bit low, and tx, armed as in section 4, waits for the line to rise, so Tlt starts when srq lets go.

## 6. The limits and the "still" words

rx counts each level down from a limit. The OSR holds the limit for lows and Y holds the limit for highs. A word that ends a level tells its length. A "still" word tells that the level reached its limit and that rx counts it again from the top. rx doesn't count about 3 us at each word, the instructions between two counts, so a "still" word comes every 514 us or so.

Who sets which limit, and when:

| Limit | Value | Set by | When |
|---|---|---|---|
| Lows | 511 us | the line driver, at start-up | before rx starts |
| Lows | 65535 us | the engine (`set_low_limit_long()`) | at the 4th "still low": a reset |
| Lows | 511 us | the engine (`set_low_limit_short()`) | when the reset's low ends |
| Highs | none | the line driver, at start-up | before rx starts |
| Highs | 511 us | the engine (`set_high_limit_short()`) | at the first "still low" of each low: an attention or a reset |
| Highs | none | rx itself (`mov y, ~null`) | when a high reaches its limit: the "still high" |

Why 511 us: nothing inside a transaction lasts that long. A bit's low or high lasts 100 us at most, a stop bit with an SRQ about 370 us, and Tlt 260 us at most. So only an attention, a reset, or the idle line after a transaction give "still" words.

What the engine does with each "still" word:

- **"Still high":** the transaction is over. The engine delivers the Listen data it was receiving, gives up a reply that hasn't started, and waits for the next attention. rx has removed the limit for highs, so an idle bus gives no words at all.
- **The first "still low" of a low:** the engine sets the high limit to 511 us, for the transaction an attention starts, and ends any data frame in progress, since no bit lasts that long. It adds 514 us to the low's length.
- **The 4th "still low" of a low (about 2056 us):** a reset. The engine resets its devices and sets the low limit to 65535 us. A Mac that is off keeps the line low for seconds or more, and the long limit makes that cost one word every 65 ms instead of one every 0.5 ms.
- **Further "still lows" during a reset:** the engine ignores them, in State_Reset.

When a low ends, the engine adds up its "still lows" and the last word's count:

| Low | What the engine takes it for |
|---|---|
| 20 to 100 us | a bit: a 1 under 50 us, a 0 from 50 us |
| 50 to 400 us, after the command | the stop bit, held longer by an SRQ |
| other lows under 500 us | a bad bit: the engine gives up the command |
| 500 to 1500 us | an attention |
| 1500 to 2000 us | an odd low: it gives up the transaction and ignores the low |
| 2000 us or more | a reset, if the 4th "still low" hasn't made it one already |

## 7. The three programs

The programs are in adb.pio, with a comment on every line. This section tells how each one works as a whole.

### adb_rx

rx runs at 2 MHz. Each counting turn is two instructions, `jmp pin` and `jmp x--`, so it takes 1 us.

```
hstart: mov x, y        High: load the high limit,
        in y, 1         and shift a 1 into the ISR (Y's bit 0 is always 1).
high:   jmp pin more    Still high: count on.
        jmp report      The line fell: report the high.
more:   jmp x-- high    Count 1 us.
        mov y, ~null    The limit ran out: remove it, and report "still high".
report: in x, 31        Shift in what is left of the count, and
        push noblock    push the word.
top:    jmp pin hstart  The line is high: go count a high.
        mov x, osr      Low: load the low limit, with no 1 in the ISR.
low:    jmp pin report  The line rose: report the low.
        jmp x-- low     Count 1 us; when the limit runs out, wrap to report
                        "still low".
```

- **The level bit.** A high shifts a 1 into the ISR before its count, and a low shifts nothing. `in x, 31` then shifts that bit up to bit 31. So bit 31 tells the level without reading the pin again.
- **The "still" words.** `jmp x--` decrements X even when it doesn't jump, so a count that runs out leaves X at ffffffff. The word is then ffffffff for a high and 7fffffff for a low.
- **`push noblock`.** If rx's FIFO is full, rx drops the word rather than stop counting. The engine notices it later (section 10).

### adb_tx

tx runs at 1 MHz, 1 us a cycle. Section 3 tells what the line driver writes into its FIFO.

1. `wait 1 irq 0` waits for the line driver to set the go flag, then `pull` takes word 0 and loads T into X and the bit count into Y. tx waits on the flag rather than on its FIFO, so that it can't take data words left over after a collision for a new word 0.
2. `wait 0 pin 0` and `wait 1 pin 0` wait for the stop bit's fall and rise. If our own SRQ holds the stop bit, the rise comes when srq lets go, and Tlt counts from there.
3. The watch loop, `jmp pin` and `jmp x--`, checks that the line stays high for 2T + 4 us: that is Tlt.
4. For each bit, tx pulls the line low for 35 us (a 1) or 65 us (a 0), lets go, waits 5 us for the line to rise, then watches the rest of the cell with the same loop.
5. If the line is low while tx watches it, another device is pulling it: tx stops and pushes Y, the bits left. Otherwise it pushes ffffffff once the stop bit is out.

### adb_srq

srq runs at the system clock, so that it pulls the line as soon as it falls.

```
        wait 0 pin 0    Wait for the stop bit's fall.
        set pins, 1     Pull the line low.
                        (wrap: the line is low, so the wait goes on at once)
```

srq never ends by itself. The line driver ends it by disabling it, then forcing `set pins, 0` to let go of the line and `jmp` back to its start.

### Forced instructions

The line driver changes the state machines' registers with forced instructions (`sm_exec()`):

| Instruction | On | Where | Why it is safe |
|---|---|---|---|
| `mov osr, ~null`, `out null, n` | rx | start-up, and `set_low_limit()` | the line driver stops rx around them, as the OSR holds all ones between the two |
| `mov y, ~null` | rx | start-up | rx isn't running yet |
| `mov y, osr` | rx | `set_high_limit_short()`, at the first "still low" | rx is counting a low, which doesn't use Y |
| `set pins, 0`, `jmp` | tx | `tx_cancel()` | the line driver has stopped tx and cleared its FIFOs |
| `set pins, 0`, `jmp` | srq | `srq_stop()` | the line driver has stopped srq |

## 8. The engine

The engine runs in the ADB interrupt and the alarm's interrupt. The line driver calls `rx_word()` for each word of rx, then `tx_result()` for each word of tx, then the engine's `alarm()` from the timer interrupt.

### States

| State | Where the engine is | What the next word does |
|---|---|---|
| State_WaitAttention | between transactions | a low of 500 to 1500 us, an attention, moves to State_Sync |
| State_Sync | the attention ended | the end of the sync's high moves to State_Command |
| State_Command | receiving the 8 command bits | each low is a bit; the 8th calls `command()` |
| State_AfterCommand | from bit 8's rise to the stop bit's end | bit 8's high, then the stop bit's low (with an SRQ, if any) |
| State_Talk | our reply is armed or going out | counts the reply's bits, for the self-check |
| State_Listen | Listen data to one of ours | collects the bits |
| State_Ignore | someone else's transaction | nothing, until it ends |
| State_Reset | a reset, after its 4th "still low" | the end of the low ends the reset |

`command()` decides everything at bit 8's rise, about 100 us before the stop bit rises: it arms tx for a Talk to one of ours, and starts srq if one of ours wants service. Both must be ready before the stop bit rises, so the engine checks rx's FIFO afterwards: if it already holds 2 words, bit 8's high and the stop bit's low, it is too late. The engine then stops tx or srq again, and counts a late arm.

### The alarm

The engine uses the alarm for one thing at a time:

- **Alarm_SRQ:** set at the stop bit's fall, when our SRQ holds it. It ends the SRQ 300 us later. If a reply is armed, the engine then sets Alarm_Deadline for it.
- **Alarm_Deadline:** set when the engine arms a reply. It gives up a reply that hasn't finished in time. This only happens when a reset holds the stop bit low; once a reply starts, it always ends in time.

### When a reply goes wrong

- **A collision.** tx stops and reports the bit. The engine stops tx and clears its FIFO. An R0 stays ready, and goes out at the next Talk R0. For a Talk R3, the engine marks the device as collided (section 9).
- **The transaction ends first.** An attention, an odd low, a "still high", a reset or a decode error cancels a reply that hasn't started.
- **The self-check.** If tx reports all sent but rx saw none of the reply's lows, tx's pin doesn't reach the line: a hardware fault. The engine counts the reply as not sent, sets `tx_fault()`, and stops answering and asking for service until something calls `clear_tx_fault()` (the simulator does).

### Our SRQ

The SRQ belongs to State_AfterCommand. The engine starts it in `command()`, and the alarm normally ends it. After each word, if the engine is in any other state, it ends the SRQ, so an error, a lost word or a reset can't leave srq holding the next fall.

## 9. Two devices at one address

TalkBox's keyboard and mouse start at the addresses a real keyboard and mouse would (2 and 3), and a real keyboard or mouse may be on the bus too. The host separates devices at one address with Talk R3 and Listen R3:

1. The host sends Talk R3 to the address. Every device there answers with a random address in its reply, after its own Tlt. The first one to start wins; the others see the collision and stop.
2. The host sends Listen R3 with a new address and the command `fe`. Only the device that didn't collide moves.
3. The host repeats until Talk R3 gets no answer.

TalkBox follows the same rules:

- **Against a real device**, tx detects the collision. The engine marks the device as collided, so the next Listen R3 `fe` doesn't move it. TalkBox's Tlt is random, 160 to 220 us in steps of 2 us, so TalkBox doesn't always win or always lose.
- **Between TalkBox's own devices**, there is only one tx. The first of them in the engine's list answers, and the engine marks the others as collided, as if they had lost.

A Talk R3 to one of ours that ends in a collision marks the device too. Each new Talk R3 sets the marks again.

## 10. The devices

A device model derives from `Adb::Device` (adb_device.h). Its `poll()` runs in the poll loop, and the engine works in the ADB interrupts. They share:

- **The R0 stage.** The poller copies a report into it with `post_r0()`, which sets the device's ready bit in a shared word. The engine sends it at the next Talk R0 to the device and clears the bit once it has gone out whole. Until then, `r0_free()` is false and the poller keeps its next report. A device with a ready bit and SRQ enabled asks for service at every command, except a Talk to its own address.
- **Registers 1 and 2.** The poller sets them with `set_reg()`. The engine sends them for a Talk R1 or R2, and doesn't answer while one is empty.
- **The events.** `check_event()` reports, one at a time, a reset (or a Flush), a handler change, then the register writes, the lowest register first. A reset drops the R0 posted before it and the writes not read yet, and `post_r0()` fails until the poller has read the reset.
- **Two interrupt hooks.** The engine calls `write_reg_irq()` for a Listen R0 to R2, and `change_handler_irq()` for a Listen R3 that asks for a handler. By default they keep the write, or switch to the handler if the device accepts it, for `check_event()`. A device that needs to act at once overrides them; they run in the interrupt, in RAM on core 1.

The engine answers Talk R3, and sets the address and SRQ enable itself. A Flush or a SendReset reaches the device as a reset event.

## 11. The hosts

We checked TalkBox against these hosts' timings, which come from the analysis of their firmware (all times about right):

| | Attention | Stop bit | SRQ sampled | Start bit looked for | Collisions |
|---|---|---|---|---|---|
| Egret (LC, IIsi, ...) | 800 us | 70 us | once, about 4 us after the stop bit's release | up to about 260 us | not detected |
| Cuda | 800 us | 70 us | once, 4.3 us after the stop bit's release | up to about 296 us | not detected |
| The SE's ADB modem (also the Plus, Classic and II design) | 792 us | 67 us | 13 us after the stop bit's release, then waits for the SRQ's end | from 35 to about 306 us | not detected |

What this means for TalkBox:

- **Tlt.** TalkBox's 160 to 220 us falls inside every host's window.
- **SRQ.** Every host samples the line a few us after it lets go of the stop bit, so srq must pull the line before that. It does, about 1 us after the stop bit's fall. TalkBox's SRQ ends 300 us after the fall, well before the SE gives up waiting for its end.
- **After an SRQ.** Egret and Cuda search by themselves: they talk to the previous address, then to the others in turn. The SE's ROM asks each device in its table in order, and starts over while an SRQ is pending.
- **Autopoll.** Egret and Cuda send a Talk R0 to the current address every few ms (a countdown of 0.933 ms passes). The SE's modem sends one about 8 ms after each transaction, to the address of the last command.
- **Address resolution.** The SE's ROM sends Talk R3 to all 16 addresses, then exactly 50 rounds of Listen R3 `fe` moves.
- **Reset.** The SE holds the line low for about 4 ms.

The simulator models the documented behaviour, Egret, and the SE (adb_controller.h, adb_egret.h, adb_se.h). Cuda isn't modelled yet; it is close to Egret.

## 12. Known races and quirks

- **rx's start-up.** rx starts at `top`, counting the level the line is at, with no limit for highs. The engine starts in State_WaitAttention, and takes the first word as following a "still high". With the Mac on, the line is high, and the first word reports a high, as it should. With the Mac off, the line is low: the engine counts one lost word, then sees a reset and sets the long limit.
- **Lost words.** rx drops a word if its FIFO is full, which takes about 8 levels (400 us of bits) without the ADB interrupt. Two words in a row that report the same level, when the first isn't a "still" word, show it. The engine counts a lost word and waits for the next attention. A reply already armed still goes out, as tx runs on its own.
- **Late arming.** See section 8: if the engine arms tx or srq after rx has seen the stop bit's rise, it stops them again. Otherwise they would take the next fall for the stop bit.
- **The alarm's latency.** The SRQ alarm may be up to about 90 us late before a host gives up waiting for the SRQ's end.
- **A host that stalls in bit 8's high.** If bit 8's high outlasts 511 us, the engine gets a "still high" in State_AfterCommand, before it has set the SRQ alarm. The rule in section 8 ends the SRQ there. Without it, srq would hold the stop bit until it became a reset. We have never seen a host do this.
- **The level counts.** rx samples the line once a microsecond, so it reads a level's length to within about 1.5 us. The engine adds 3 us for the instructions rx doesn't count (2.6 to 4.4 us for a low, 2.0 to 3.9 us for a high, measured in the simulator).
