/*
 * Simulator setup: the display is a window, the serial console is the
 * terminal.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <sys/stat.h>

#include <string>

#include "tdl_common.h"
#include "tdl_disp_sim.h"
#include "tdl_gpio_sim.h"
#include "tdl_event_gpio.h"
#include "tdl_flash_linux.h"

#include "init.h"
#include "events.h"
#include "ui.h"
#include "adb_power.h"
#include "log_subsystems.h"

/* The board: the menu buttons, on 0.7's pins like the rest of the
 * simulated board (sim_adb.cpp)
 */
#define BTN_BACK_PIN	10	/* K4, "*" */
#define BTN_OK_PIN	11	/* K3, "#" */
#define BTN_NEXT_PIN	12	/* K2, "<", down */
#define BTN_PREV_PIN	27	/* K1, ">", up */

static struct termios	s_saved_termios;
static bool		s_stdin_eof;
/* The terminal types on the Mac, not on TalkBox's console */
static bool		s_to_mac;

/* Switches the terminal between TalkBox's console and the Mac */
#define KEY_SWITCH	0x1d	/* Ctrl-] */
/* On TalkBox's console: plug in or unplug the fake USB keyboard and mouse */
#define KEY_USB_KEYBOARD	'K'
#define KEY_USB_MOUSE		'M'

static void restore_terminal(void)
{
	tcsetattr(STDIN_FILENO, TCSANOW, &s_saved_termios);
}

static void restore_terminal_signal(int sig)
{
	restore_terminal();
	signal(sig, SIG_DFL);
	raise(sig);
}

/* Like a serial terminal: keys arrive one by one, without echo, and
 * Enter as a CR. Ctrl-C still works.
 */
static void setup_terminal(void)
{
	struct termios t;

	if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &s_saved_termios) != 0)
		return;
	t = s_saved_termios;
	t.c_lflag &= ~(ICANON | ECHO);
	t.c_iflag &= ~ICRNL;
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	if (tcsetattr(STDIN_FILENO, TCSANOW, &t) != 0)
		return;
	atexit(restore_terminal);
	signal(SIGINT, restore_terminal_signal);
	signal(SIGTERM, restore_terminal_signal);
}

int getchar_timeout_us(uint32_t timeout_us)
{
	struct pollfd pfd = { STDIN_FILENO, POLLIN, 0 };
	unsigned char c;

	if (s_stdin_eof) {
		usleep(timeout_us);
		return PICO_ERROR_TIMEOUT;
	}
	if (poll(&pfd, 1, (timeout_us + 999) / 1000) <= 0)
		return PICO_ERROR_TIMEOUT;
	if (read(STDIN_FILENO, &c, 1) != 1) {
		s_stdin_eof = true;
		return PICO_ERROR_TIMEOUT;
	}
	if (c == KEY_SWITCH) {
		s_to_mac = !s_to_mac;
		printf(s_to_mac ? "[typing on the Mac; Ctrl-] for TalkBox's console]\n" :
				  "[TalkBox's console; Ctrl-] to type on the Mac, K and M to plug "
				  "the USB keyboard and mouse]\n");
		return PICO_ERROR_TIMEOUT;
	}
	if (s_to_mac) {
		sim_adb_type(c);
		return PICO_ERROR_TIMEOUT;
	}
	if (c == KEY_USB_KEYBOARD || c == KEY_USB_MOUSE) {
		sim_usb_plug(c == KEY_USB_MOUSE);
		return PICO_ERROR_TIMEOUT;
	}
	return c;
}

Tdl::Display *sim_init(void)
{
	setup_terminal();

	Tdl::DispSim *disp = new Tdl::DispSim(128, 64, Tdl::fmt_mono);
	/* A blue OLED */
	disp->set_mono_colour(0x40a8ff);
	disp->set_pixel_grid(true);
	/* The window's keys work them too */
	disp->add_button("\u25b2", BTN_PREV_PIN, false, "Up");
	disp->add_button("\u25bc", BTN_NEXT_PIN, false, "Down");
	disp->add_button("\u2714", BTN_OK_PIN, false, "Return", 0x40d040);
	disp->add_button("\u2718", BTN_BACK_PIN, false, "Escape", 0xe04040);
	/* Captures the keyboard and mouse for the Mac (sim_adb.cpp) */
	disp->add_capture_button("ADB");
	if (disp->setup() != 0) {
		tlog_alert(LogSub_Ui, "no display window");
		delete disp;
		return nullptr;
	}
	disp->clear();

	return disp;
}

static void add_button(unsigned int pin, Tdl::EventReceiver *target, uint32_t ev,
		       uint32_t up_ev = 0, uint32_t long_ev = 0, bool repeat = false)
{
	(new Tdl::PolledEventGpio(Tdl::GPIOPinSim(pin), false, target, ev, up_ev,
				  BTN_DEBOUNCE_MS, long_ev,
				  long_ev ? BTN_LONG_PRESS_MS : 0,
				  repeat ? BTN_REPEAT_DELAY_MS : 0, BTN_REPEAT_MS))->attach();
}

void init_buttons(Tdl::EventReceiver *target)
{
	/* Up and Down repeat while held, and tell when they are released */
	add_button(BTN_PREV_PIN, target, UI_EV_PREV, UI_EV_PREV_UP, 0, true);
	add_button(BTN_NEXT_PIN, target, UI_EV_NEXT, UI_EV_NEXT_UP, 0, true);
	/* Long presses on OK and Back, for the EditPage; other pages take them as Back
	 * (ui.cpp)
	 */
	add_button(BTN_OK_PIN, target, UI_EV_OK, 0, UI_EV_OK_LONG);
	add_button(BTN_BACK_PIN, target, UI_EV_BACK, 0, UI_EV_BACK_LONG);
}

/* The settings' flash (init.h): a file, two sectors, in ~/.talkbox-sim/
 * (made if missing), so that they last across runs and rebuilds
 */
Tdl::Flash *settings_flash(void)
{
	const char *home = getenv("HOME");
	std::string dir = std::string(home ? home : ".") + "/.talkbox-sim";

	mkdir(dir.c_str(), 0755);
	return new Tdl::FlashLinux((dir + "/flash.bin").c_str(),
				   2 * Tdl::FlashLinux::bank_base_size());
}

void factory_reset(void)
{
	Tdl::Flash *settings = settings_flash();

	printf("[sim] factory reset: erasing the settings\n");
	settings->erase(0, settings->size());
	delete settings;
	restart();
}

/* A restart (init.h) runs the program again, as it was started */
void restart(void)
{
	static char cmdline[4096];
	char *argv[64];
	unsigned int argc = 0;
	FILE *f = fopen("/proc/self/cmdline", "r");
	size_t len = f ? fread(cmdline, 1, sizeof(cmdline) - 1, f) : 0;

	if (f)
		fclose(f);
	for (size_t at = 0; at < len && argc < 63; at += strlen(cmdline + at) + 1)
		argv[argc++] = cmdline + at;
	argv[argc] = nullptr;
	printf("[sim] restarting\n");
	fflush(stdout);
	restore_terminal();
	if (argc)
		execv("/proc/self/exe", argv);
	perror("[sim] restart");
	_exit(1);
}

bool restart_buttons_held(void)
{
	static Tdl::GPIOPin prev = Tdl::GPIOPinSim(BTN_PREV_PIN);
	static Tdl::GPIOPin next = Tdl::GPIOPinSim(BTN_NEXT_PIN);
	static Tdl::GPIOPin back = Tdl::GPIOPinSim(BTN_BACK_PIN);

	return !prev.get() && !next.get() && !back.get();
}

/* The bomb's end (init.h). No interrupts to turn off: the window's
 * thread keeps the screen and the buttons going.
 */
/* No power key pins nor +5 V here, so the Mac is always on */
void power_configure(Adb::Power *power)
{
	power->configure(-1, -1);
}

Tdl::INA226 *power_monitor(void)
{
	return nullptr;
}

void panic_halt(void)
{
	unsigned int held = 0;

	fflush(stdout);
	for (;;) {
		held = restart_buttons_held() ? held + 1 : 0;
		if (held >= RESTART_HOLD_MS)
			restart();
		usleep(1000);
	}
}

void sim_poll(void)
{
	/* Let time pass, rather than spin a CPU */
	usleep(1000);
}
