#!/usr/bin/env python3
"""
Checks that core 1 reaches no flash once it is running (src/core1_guard.h).

From core 1's entry points (ROOTS), follows the direct calls and branches
through the code in RAM, in the disassembled .elf. It fails on:
- a call or branch into flash, directly or through a linker veneer (a
  stub next to the caller that jumps to a far function: its name says
  where);
- an address in flash loaded from a literal pool (constant data or a
  function pointer in flash).

Indirect calls (virtual methods, function pointers) can't be followed:
the virtual methods core 1 runs are in ROOTS, and -v lists the indirect
call sites seen, for review. What is set up before core 1 is guarded
(Core1::start(), core1_guard_start()) is not checked: it may use flash.
At run time, core 1's MPU catches what this misses.

Usage: check_core1_ram.py [-v] [--objdump PATH] talkbox.elf
"""

import re
import subprocess
import sys

# Core 1's entry points, demangled: its interrupt and fault handlers, its
# loop, and the virtual methods called through it
ROOTS = [
    # Interrupts: the PIO's, the timer's (which calls the alarm's
    # callback through a table, TDL's, which calls the timer's due() and
    # handler(), which calls the engine's callback)
    # The PIO blocks' first lines (ADB on PIO0, LocalTalk on PIO1): TDL's
    # vector handlers (tdl_pio_rp2040.cpp), which call the firmware's
    # callbacks through their InterruptPio
    'void (anonymous namespace)::handler<0u, 0u>()',
    'void (anonymous namespace)::handler<1u, 0u>()',
    'Adb::LineDriverPio::pio_irq(void*, int)',
    'Lt::Rx::pio_irq(void*, int)',
    # LocalTalk's sender, on PIO1's second line, and the Engine's poll,
    # which the loop calls through a pointer
    'void (anonymous namespace)::handler<1u, 1u>()',
    'Lt::Tx::irq(void*, int)',
    'Lt::Engine::poll()',
    'hardware_alarm_irq_handler',
    'Tdl::TimerIrq::alarm(unsigned int)',
    'Tdl::OneShotTimer::due()',
    'Tdl::Interrupt::handler()',
    'Adb::LineDriverPio::timer_irq(void*, int)',
    # The fault handler (core1_guard.cpp), and tb_panic(), which core 1
    # may call (panic.cpp)
    'core1_memmanage',
    'core1_fault',
    'tb_panic(char const*)',
    # The loop, and the pollers it calls through pointers
    'Core1::run()',
    'Core1::Checks::poll()',
    'Adb::Keyboard::poll()',
    'Adb::Mouse::poll()',
    # The devices' methods the engine calls through pointers, in its interrupts
    'Adb::Device::write_reg_irq(unsigned int, unsigned char const*, unsigned int)',
    'Adb::Device::change_handler_irq(unsigned int)',
    # The engine's handlers, which the line driver's interrupts call
    'Adb::Engine::rx_word(unsigned long)',
    'Adb::Engine::tx_result(unsigned long)',
    'Adb::Engine::alarm()',
]

# Roots that may be missing: the linker drops them while nothing calls
# them
OPTIONAL = {
    'tb_panic(char const*)',
}

# Allowed, with the reason: function -> what it may reach in flash
# ('literal': flash addresses in its literal pool; else a function name)
ALLOWED = {
    # Reads flash on purpose, to test the guard
    'core1_guard_test()': {'literal'},
    # Core 0's bomb, only called on core 0
    'tb_panic(char const*)': {'bomb(char const*)'},
}

FUNC = re.compile(r'^([0-9a-f]{8}) <(.*)>:$')
BRANCH = re.compile(r'^\s*[0-9a-f]+:\s+(?:bl|blx|b|b\.[nw]|b[a-z]{2}(?:\.[nw])?|cbn?z)\s+'
                    r'(?:r\d+, )?([0-9a-f]{8}) <(.+?)(?:\+0x[0-9a-f]+)?>\s*$')
INDIRECT = re.compile(r'^\s*([0-9a-f]+):\s+(?:blx|bx)\s+(r\d+|ip)\b')
WORD = re.compile(r'^\s*[0-9a-f]+:\s+\.word\s+0x([0-9a-f]{8})')


def in_ram(a):
    return 0x20000000 <= a < 0x30000000


def flash_ranges(objdump, elf):
    """The flash image's sections, as (start, end)"""
    out = subprocess.run([objdump, '-h', elf], capture_output=True, text=True,
                         check=True).stdout
    ranges = []
    for line in out.splitlines():
        f = line.split()
        if len(f) >= 4 and f[0].isdigit():
            size, vma = int(f[2], 16), int(f[3], 16)
            if 0x10000000 <= vma < 0x20000000 and size:
                ranges.append((vma, vma + size))
    return ranges


def main(argv):
    verbose = False
    objdump = 'arm-none-eabi-objdump'
    args = []
    i = 0
    while i < len(argv):
        if argv[i] == '-v':
            verbose = True
        elif argv[i] == '--objdump':
            i += 1
            objdump = argv[i]
        else:
            args.append(argv[i])
        i += 1
    if len(args) != 1:
        sys.exit(__doc__.strip().splitlines()[-1])
    elf = args[0]

    dis = subprocess.run([objdump, '-d', '-C', '--no-show-raw-insn', elf],
                         capture_output=True, text=True, check=True).stdout
    ranges = flash_ranges(objdump, elf)
    addr = {}
    calls = {}
    words = {}
    indirect = {}
    func = None
    for line in dis.splitlines():
        m = FUNC.match(line)
        if m:
            func = m.group(2)
            addr[func] = int(m.group(1), 16)
            calls.setdefault(func, set())
            words.setdefault(func, set())
            indirect.setdefault(func, [])
            continue
        if not func:
            continue
        m = BRANCH.match(line)
        if m:
            calls[func].add((int(m.group(1), 16), m.group(2)))
            continue
        m = WORD.match(line)
        if m:
            words[func].add(int(m.group(1), 16))
            continue
        m = INDIRECT.match(line)
        if m and m.group(2) != 'lr':
            indirect[func].append(m.group(1))

    # A veneer jumps to the address in its literal pool
    by_addr = {a: f for f, a in addr.items()}
    def target(name):
        if name.endswith('_veneer'):
            for w in words.get(name, ()):
                if (w & ~1) in by_addr:
                    return by_addr[w & ~1]
        return name

    errors = []
    missing = [r for r in ROOTS if r not in addr and r not in OPTIONAL]
    for r in missing:
        errors.append('root %s: not in the .elf (renamed? update ROOTS)' % r)
    for r in ROOTS:
        if r in addr and not in_ram(addr[r]):
            errors.append('%s: in flash, at %08x' % (r, addr[r]))

    seen = set()
    stack = [r for r in ROOTS if r in addr and in_ram(addr[r])]
    while stack:
        f = stack.pop()
        if f in seen:
            continue
        seen.add(f)
        allowed = ALLOWED.get(f, set())
        for a, t in sorted(calls[f]):
            if t == f:
                continue
            if not in_ram(a) or t.endswith('_veneer'):
                t = target(t)
                if t not in allowed:
                    errors.append('%s: calls %s, in flash' % (f, t))
            else:
                stack.append(t)
        if 'literal' not in allowed:
            for w in sorted(words[f]):
                if any(s <= w < e for s, e in ranges):
                    errors.append('%s: loads %08x, an address in flash' % (f, w))

    if verbose:
        print('check_core1_ram: %d functions reached from core 1' % len(seen))
        for f in sorted(seen):
            for at in indirect[f]:
                print('  indirect call in %s at %s' % (f, at))
    if errors:
        print('check_core1_ram: core 1 reaches flash (src/core1_guard.h):', file=sys.stderr)
        for e in errors:
            print('  ' + e, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
