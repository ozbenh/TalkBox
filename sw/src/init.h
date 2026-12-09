#ifndef __INIT_H
#define __INIT_H

/* Platform setup: pico_init.cpp on the Pico, sim_init.cpp in the
 * simulator. Each returns the display, or nullptr on failure.
 */

#include <cstdint>

#include "tdl_display.h"
#include "tdl_event.h"
#include "tdl_async_event.h"

class Core1;

namespace Tdl {
	class Flash;
	class INA226;
};

namespace Adb {
	class Power;
};

/* The menu buttons: the display module's keys, on header J8, to ground,
 * so active low
 */
#define BTN_BACK_PIN	10	/* K4, "*" */
#define BTN_OK_PIN	11	/* K3, "#" */
#define BTN_NEXT_PIN	12	/* K2, "<", down */
#define BTN_PREV_PIN	27	/* K1, ">", up */

/* Their debouncing, how long OK must be held to mean Back, and Up and
 * Down's autorepeat: after held that long, then every BTN_REPEAT_MS
 */
#define BTN_DEBOUNCE_MS		20
#define BTN_LONG_PRESS_MS	700
#define BTN_REPEAT_DELAY_MS	1000
#define BTN_REPEAT_MS		250

/* The menu buttons, sending their events to target: on the Pico, the
 * pins above; in the simulator, the window's
 */
void init_buttons(Tdl::EventReceiver *target);

/* Launch core 1 with the ADB devices (core1.h). On the Pico, core 1
 * itself; in the simulator, a thread, with the simulated chip, ADB line
 * and Mac
 */
Core1 *core1_launch(void);

/* For the bomb (panic.h). Stop core 1, wherever it is, and release the
 * ADB line.
 */
void core1_stop(void);

/* The bomb's end, on core 0: the console's last lines out, then
 * interrupts off for good (on the Pico) and the buttons watched: Prev,
 * Next and Back held together restart.
 */
[[noreturn]] void panic_halt(void);

/* Restarting by hand, the bomb's way out and a human watchdog: Prev,
 * Next and Back held together for RESTART_HOLD_MS (panic.h). Whether
 * they are held now, read straight from the pins; and the restart (on
 * the Pico, the watchdog's reset; in the simulator, the program run
 * again).
 */
#define RESTART_HOLD_MS	50
bool restart_buttons_held(void);

#ifndef SIM
/* Bring the CYW43 up, the radio that Bluetooth and Wi-Fi share, on the first call: later
 * calls only return how it went. Bt::init() and Wifi::init() both call it. Returns false
 * if the chip failed to start.
 */
bool cyw43_up(void);
#endif
[[noreturn]] void restart(void);

/* Erase the settings and Bluetooth's storage (its devices and their keys), then restart:
 * TalkBox comes back as it left the factory. The simulator, whose Bluetooth keeps nothing,
 * erases its settings' file.
 */
[[noreturn]] void factory_reset(void);

/* Give ADB's power key and +5 V their pins (adb_power.h). On the Pico, GP9
 * grounds pin 2 through Q4, GP7 reads the button through Q3 (and sees GP9's
 * press too), and GP26 reads the +5 V through R35/R36. The simulator has none.
 */
void power_configure(Adb::Power *power);

/* U6, the INA226 that measures the current TalkBox draws from ADB's +5 V across R38. On the
 * Pico, find it at 0x40 on the display's I2C bus, after pico_init(), and return nullptr if
 * the board doesn't have it. The simulator has none.
 */
#define POWER_SHUNT_MOHM	100	/* R38 */
Tdl::INA226 *power_monitor(void);

/* Where the settings are kept (a Tdl::KVStore's region): on the Pico,
 * two sectors of flash just below Bluetooth's; in the simulator, a file,
 * ~/.talkbox-sim/flash.bin
 */
Tdl::Flash *settings_flash(void);

#ifdef SIM
Tdl::Display *sim_init(void);

/* Run the simulation on every pass of the main loop */
void sim_poll(void);

/* The window's keyboard and mouse, and the terminal's typing, to the
 * simulated Mac through TalkBox's devices: their HID device, in the
 * manager (hid_manager.h), and a character typed (sim_adb.cpp)
 */
void sim_adb_hid(void);
void sim_adb_type(int c);

/* The fake USB keyboard (0) and mouse (1): their HID devices, at startup, and plugging one
 * in, or unplugging it if it is plugged in (usb_host_sim.cpp)
 */
void sim_usb_host(void);
void sim_usb_plug(unsigned int i);

/* Stand-ins for the Pico SDK's, on the terminal (sim_init.cpp) */
#define PICO_ERROR_TIMEOUT	(-1)
int getchar_timeout_us(uint32_t timeout_us);
#else
#include "pico/stdlib.h"

Tdl::Display *pico_init(void);
#endif

#endif /* __INIT_H */
