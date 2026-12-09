#ifndef __PLACEMENT_H
#define __PLACEMENT_H

/*
 * What runs on which core, to move things around. Each piece takes its
 * interrupts and its polling on the core that starts it, and assumes
 * nothing else about it: only who starts it depends on these.
 */

/* LocalTalk: 0 or 1. On 0, it is deaf while flash is written (core 0's
 * interrupts are then off); on 1, all it runs must be in RAM (ld/README,
 * tools/check_core1_ram.py)
 */
#ifndef TALKBOX_LT_CORE
#define TALKBOX_LT_CORE		1
#endif

#if TALKBOX_LT_CORE != 0 && TALKBOX_LT_CORE != 1
#error TALKBOX_LT_CORE must be 0 or 1
#endif

/* USB host (TALKBOX_USB_HOST_PIO): 0 for now. On 1, all it runs would have
 * to be in RAM and checked (ld/README, tools/check_core1_ram.py), which it
 * isn't yet
 */
#ifndef TALKBOX_USB_CORE
#define TALKBOX_USB_CORE		0
#endif

#if TALKBOX_USB_CORE != 0
#error TALKBOX_USB_CORE must be 0 for now
#endif

#endif /* __PLACEMENT_H */
