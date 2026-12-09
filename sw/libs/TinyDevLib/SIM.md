# Simulating your firmware with TinyDevLib

TinyDevLib's simulator platform (`TDL_PLATFORM_SIM`) runs your firmware
on your desktop machine (Linux or macOS) instead of on the
microcontroller. The firmware's code is the same; what changes is what
it talks to. Instead of a real chip and real wires, it gets:

- **cores**, which are threads on your machine, running your code;
- a **board**, which is everything else: the chip's pins, its
  peripherals (timers, the Pico's PIO), and whatever hardware you wire
  to it (a button, a bus, another chip). Each of these is a small
  **model**, simulated in **simulated time**;
- optionally a **window** (SDL), standing in for the display and a row
  of buttons.

What it is for: running and debugging code without hardware, and
testing it against models of the hardware around it, repeatably, faster
than real time if you like.

What it is not: an instruction-set emulator or an electronics simulator.
The cores run at your machine's speed, so the simulator checks the
logic of your code, not how long it takes. The board is digital and
behavioural: a wire is high, low, or undefined, with no voltages.

## The pieces

### Cores

`Tdl::run()` starts your program: call it from `main()`, with your real
entry point.

```cpp
int main(int argc, char **argv)
{
	return Tdl::run(app_main, argc, argv);
}
```

`app_main` runs as core 0. `Tdl::Core::start_secondary(1, fn, ctx)`
starts core 1 running `fn(ctx)`, as `multicore_launch_core1()` would on
a Pico. `Tdl::Core::current()` tells your code which core it is on.

The same calls work on the Pico, so the firmware doesn't need to know
where it runs.

### Nets and pins

A **net** is a wire. A **pin** is one thing attached to it, which can:

- drive it high, or drive it low;
- let go of it (hi-Z);
- pull it high or low, weakly: a pull-up resistor is just a pin that
  pulls, with nothing behind it.

The net's level comes from all its pins: a drive beats a pull, which
beats nothing. Two pins driving opposite ways is a **conflict**; with
nothing driving or pulling, the net **floats**. Either way its level is
*undefined*, and the board logs it.

Each of the chip's GPIOs has a net (`Sim::gpio_net(n)`): your
firmware's `GPIOPin` drives or reads it, and your models attach their
own pins to the same net. That is the wiring.

### Models

A **model** (`Sim::Model`) is a black box with pins. Its `tick()` is
called when something it cares about happens:

- a net it watches changed (its pin was created with the model as its
  *watcher*);
- a **wake-up** it asked for is due (`Sim::Wakeup`: at a time, after a
  delay, or periodically);
- another thread handed it something and marked it (`mark()`).

In `tick()` a model reads its nets and sets its pins. It doesn't need
to know why it was called: it just looks at the state of things.

A **clocked object** (`Sim::Clocked`) is synchronous logic instead: its
`clock()` runs on the edges of a clock (`Sim::Clk`), and it only looks
at its inputs then, as a flip-flop does.

### Simulated time and instants

Time on the board is counted in picoseconds. The board goes from one
**instant** to the next, an instant being a time where something is
due. At each instant, the clocked objects due on a clock edge go first,
seeing everything as it was just before (as flip-flops do); then the
wake-ups due; then the board repeats, until nothing changes:

1. work out the level of every net that was written to;
2. find the models watching the nets that changed;
3. tick them (their writes go back to step 1).

So a chain of models with no delay between them settles within the
instant, the way logic gates settle. A loop that never settles (a model
that inverts its own output, say) is cut short with a message.

Time can follow your wall clock (**real time**, the default, for running
the application) or jump straight from one instant to the next (**fast**,
for tests).

### The board's thread

The board runs on a thread of its own (`board->start_thread()`), or
from one of your cores' poll loops (`board->attach(&loop)`), which is
what TalkBox does: its core 1 also runs the board.

Your cores and the board can't touch each other's data directly: cores
write pins, read nets, and mark models. That keeps the board's state
single-threaded, and the models simple.

### Interrupts and timers

Board models can interrupt a core, as peripherals do. An interrupt
(`Tdl::Interrupt` and its subclasses: `InterruptGpio`, a timer,
`InterruptPio`) belongs to the core that creates it. In the simulator,
its handler runs **on that core's thread, interrupting it**, through a
signal, so your main code really is stopped while the handler runs.
`Tdl::Core::mask()` and `unmask()` hold interrupts back, as
`save_and_disable_interrupts()` does on a Pico.

Because they run inside a signal, handlers in the simulator may only do
what is safe there: no memory allocation, no `printf()`, no locks your
main code might hold. Use the interrupt-safe tools (async events,
`Shared*` queues, pins) instead. These are good rules for real
interrupt handlers anyway.

`OneShotTimer` and `RepeatingTimer` are timers on the board's simulated
time (`timer_now_us()`).

### A simulated Pico

`Sim::Rp2040` simulates an RP2040 or RP2350: its pads (with the input
synchronizer's two-cycle delay), its PIO blocks running your PIO
programs instruction by instruction. Your firmware drives the PIO
through TDL (`tdl_pio_rp2040.h`): on a Pico these are inline calls to
the SDK, in the simulator they act on the simulated blocks. Build
pioasm's headers with `PICO_NO_HARDWARE=1` in the simulator: they then
give their instructions and wrap only (`TDL_PIO_PROGRAM()`), and need
nothing of the SDK. Time (`timer_now_us()`), random numbers
(`rand32()`) and code kept in RAM (`TDL_RAM_FUNC()`) go through TDL
too.

## An example: an AND gate

The firmware drives GPIO 2 and GPIO 3, and reads GPIO 4. On the board,
an AND gate takes GPIO 2 and 3 as inputs, and drives GPIO 4.

The model:

```cpp
#include "tdl_gpio_sim.h"
#include "tdl_sim_board.h"

using namespace Tdl;

/* GPIO 4 = GPIO 2 AND GPIO 3 */
class AndGate : public Sim::Model {
public:
	AndGate(Sim::Board *board)
		: Sim::Model(board),
		  a(Sim::gpio_net(2), "and.a", Sim::Pin::HIZ, this),
		  b(Sim::gpio_net(3), "and.b", Sim::Pin::HIZ, this),
		  y(Sim::gpio_net(4), "and.y", Sim::Pin::DRIVE_LOW) { }

protected:
	/* An input changed: look at both, set the output */
	virtual void tick(unsigned int reasons)
	{
		y.set(a.high() && b.high() ? Sim::Pin::DRIVE_HIGH
					   : Sim::Pin::DRIVE_LOW);
	}

private:
	Sim::Pin a, b, y;
};
```

Its inputs are pins that only watch (hi-Z, with the gate as their
watcher): the gate is told when GPIO 2 or 3 changes. Its output drives
GPIO 4.

The program:

```cpp
#include <cstdio>

#include "tdl_common.h"
#include "tdl_gpio.h"
#include "tdl_sim_board.h"

static int app_main(int argc, char **argv)
{
	/* The board: run() created it */
	Sim::Board *board = Sim::Board::get();
	AndGate gate(board);

	board->start_thread();

	/* The firmware's side: as it would be on the chip */
	GPIOPin in_a(2, gpio_output, false);
	GPIOPin in_b(3, gpio_output, false);
	GPIOPin out(4, gpio_input);

	for (int i = 0; i < 4; i++) {
		in_a.set(i & 1);
		in_b.set(i & 2);
		/* Give the board time to see the change */
		Sim::clock_sleep_us(1);
		printf("%d AND %d = %d\n", i & 1, (i & 2) >> 1, out.get());
	}
	board->stop();
	return 0;
}

int main(int argc, char **argv)
{
	return Tdl::run(app_main, argc, argv);
}
```

Built with `-DTDL_PLATFORM=TDL_PLATFORM_SIM -DTDL_INLINE_GPIO=TDL_GPIO_SIM`
and TDL's `tdl_platform_sim.cpp`, `tdl_platform_linux.cpp`,
`tdl_core_thread.cpp`, `tdl_sim_sched.cpp`, `tdl_sim_board.cpp`,
`tdl_gpio_sim.cpp`, `tdl_interrupt.cpp`, `tdl_shared_queue.cpp`,
`tdl_poll.cpp`, `tdl_async_event.cpp` and `tdl_event.cpp`, it prints the
AND gate's truth table:

```
0 AND 0 = 0
1 AND 0 = 0
0 AND 1 = 0
1 AND 1 = 1
```

`Sim::clock_sleep_us()` is there because your cores are infinitely fast
compared with the simulation: without it, the program could set its
pins and read GPIO 4 before the board has even looked. A real chip
would have taken a few nanoseconds too.

## Things to know

- **Pulses**: a pin a core sets and clears again before the board runs
  an instant is never seen by the board. Give it time
  (`Sim::clock_sleep_us()`) when it matters, as when bit-banging.
- **Fast mode** never waits for your cores: with cores on other threads
  than the board's, their handlers may run behind in simulated time.
  Tests that need exact timing run everything from the board's thread.
- **Models create their pins and wake-ups when they are made**, never
  from `tick()`.
- **A model's API called from your firmware** (as the PIO's is) may be called from an interrupt handler: it only sets state that
  is safe to share and marks the model, which does the work in its
  `tick()`.
- **Undefined nets** are logged once each time they become undefined:
  conflicts always, floating nets when a model reads them.

The headers say more: `tdl_sim_board.h` (the board), `tdl_core.h` (the
cores), `tdl_interrupt.h` and `tdl_timer.h` (interrupts and timers),
`tdl_gpio_sim.h` (the GPIOs), `tdl_rp2040_sim.h` and `tdl_pio_rp2040.h`
(the simulated Pico).
