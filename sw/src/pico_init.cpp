#include <stdio.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/i2c.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"

#include "pico/btstack_flash_bank.h"
#include "pico/cyw43_arch.h"

#include "tdl_common.h"
#include "tdl_core.h"
#include "tdl_i2c_rp2040.h"
#include "tdl_disp_SSD1306.h"
#include "tdl_disp_SH1106.h"
#include "tdl_i2c_detect.h"
#include "tdl_ina226.h"
#include "tdl_flash_rp2040.h"
#include "tdl_event_gpio.h"
#include "tdl_poll.h"

#include "init.h"
#include "events.h"
#include "core1.h"
#include "core1_guard.h"
#include "net/localtalk/engine.h"
#include "placement.h"
#include "panic.h"
#include "adb_power.h"
#include "log_subsystems.h"

/* 1: wait at boot for a terminal on the USB console, and a key */
#define WAIT_FOR_CONSOLE	0

#define DISP_I2C_PORT	i2c0
/* GPIO numbers, not pin numbers: GP20 is pin 26, GP21 is pin 27 */
#define DISP_I2C_SDA	20
#define DISP_I2C_SCL	21
#define DISP_I2C_BAUDS	400000
#define DISP_I2C_ADDR	0x3c
/* U6, the INA226, on the same bus (A0 and A1 to ground) */
#define POWER_I2C_ADDR	0x40
/* The module may not answer right after power-up (its controller held in
 * reset a moment): this long for things to settle, then the probe tried
 * every DISP_PROBE_EVERY_MS for up to DISP_PROBE_MS more
 */
#define DISP_SETTLE_MS		100
#define DISP_PROBE_MS		500
#define DISP_PROBE_EVERY_MS	10

#define ADB_RX_PIN		5
#define ADB_TX_PIN		6
#define ADB_PSW_RX_PIN		7
#define ADB_PSW_TX_PIN		9
#define ADB_5V_SENSE_PIN	26
/* The +5 V's divider, R35 100 k over R36 68 k */
#define ADB_5V_R_TOP		100.0f
#define ADB_5V_R_BOTTOM		68.0f
/* The data, then pair A's and pair B's enables, in a row (net/localtalk/tx.pio) */
#define LT_TXD_PIN		0
#define LT_RXA_PIN		3
#define LT_RXB_PIN		4
/* U4, the USB host sockets' power switch: its enable, and its fault
 * output (low on an over-current or over-temperature, R33 pulls it up)
 */
#define USB_HOST_PWR_PIN	8
#define USB_HOST_FLT_PIN	22

static Tdl::Display *init_display(void)
{
	/* Initialize I2C for the display */
	i2c_init(DISP_I2C_PORT, DISP_I2C_BAUDS);
	gpio_set_function(DISP_I2C_SDA, GPIO_FUNC_I2C);
	gpio_set_function(DISP_I2C_SCL, GPIO_FUNC_I2C);
	gpio_pull_up(DISP_I2C_SDA);
	gpio_pull_up(DISP_I2C_SCL);
	Tdl::I2CDev *i2c_disp = new Tdl::I2CDevRP2040(DISP_I2C_ADDR, DISP_I2C_PORT, DISP_I2C_BAUDS);
	if (i2c_disp->configure() != 0) {
		tlog_alert(LogSub_Ui, "display: I2C bus setup failed");
		return nullptr;
	}
	/* The modules come with an SSD1306 (or SSD1315) or an SH1106 */
	Tdl::I2CDisplay kind;
	unsigned int ms = DISP_SETTLE_MS;

	sleep_ms(DISP_SETTLE_MS);
	while ((kind = Tdl::i2c_detect_display(i2c_disp)) == Tdl::I2C_DISPLAY_NONE &&
	       ms < DISP_SETTLE_MS + DISP_PROBE_MS) {
		sleep_ms(DISP_PROBE_EVERY_MS);
		ms += DISP_PROBE_EVERY_MS;
	}

	Tdl::Display *disp;
	switch (kind) {
	case Tdl::I2C_DISPLAY_SH1106:
		tlog_info(LogSub_Ui, "display: SH1106 (after %u ms)", ms);
		disp = new Tdl::DispSH1106(i2c_disp);
		break;
	case Tdl::I2C_DISPLAY_SSD1306:
		tlog_info(LogSub_Ui, "display: SSD1306 or SSD1315 (after %u ms)", ms);
		disp = new Tdl::DispSSD1306(i2c_disp);
		break;
	default:
		tlog_alert(LogSub_Ui, "display: none found at 0x%02x (tried for %u ms)",
			   DISP_I2C_ADDR, ms);
		return nullptr;
	}
	if (disp->setup() != 0) {
		tlog_alert(LogSub_Ui, "display: setup failed");
		return nullptr;
	}
	disp->clear();

	return disp;
}

Tdl::INA226 *power_monitor(void)
{
	Tdl::I2CDev *dev = new Tdl::I2CDevRP2040(POWER_I2C_ADDR, DISP_I2C_PORT, DISP_I2C_BAUDS);
	Tdl::INA226 *ina = new Tdl::INA226(dev);

	if (ina->setup() != Tdl::ERR_OK) {
		tlog_alert(LogSub_Sys, "power: no INA226 at 0x%02x", POWER_I2C_ADDR);
		delete ina;
		delete dev;
		return nullptr;
	}
	tlog_info(LogSub_Sys, "power: INA226 at 0x%02x", POWER_I2C_ADDR);
	return ina;
}

static Core1 *s_core1;
static volatile bool s_core1_ready;

/* LocalTalk, on the calling core and loop (nullptr: its default one) */
static void start_localtalk(Tdl::PollLoop *loop)
{
	static const Lt::Engine::Pins pins = { LT_RXA_PIN, LT_RXB_PIN, LT_TXD_PIN };

	Lt::engine()->start(loop, &pins);
}

/* Core 1. Its set-up may use flash; then the guard (core1_guard.h): RAM
 * only from there, this function included
 */
static void TDL_RAM_FUNC(core1_main)(void *ctx)
{
	s_core1->start(ADB_RX_PIN, ADB_TX_PIN);
#if TALKBOX_LT_CORE == 1
	start_localtalk(&s_core1->loop);
#endif
	core1_guard_start();
	__dmb();
	s_core1_ready = true;
	s_core1->run();
}

/* Back once core 1 is set up and guarded: core 0 may then write flash
 * (PICO_FLASH_ASSUME_CORE1_SAFE), so it must be launched before
 * Bluetooth starts. Or once it bombed setting up: Core1Watch then tells.
 */
Core1 *core1_launch(void)
{
	Core1Bomb b;

	s_core1 = new Core1();
	Tdl::Core::start_secondary(1, core1_main, nullptr);
	while (!s_core1_ready && !core1_guard_bomb(&b))
		tight_loop_contents();
	__dmb();
#if TALKBOX_LT_CORE == 0
	start_localtalk(nullptr);
#endif
	return s_core1;
}

void core1_stop(void)
{
	multicore_reset_core1();
	s_core1->line.stop();
}

bool cyw43_up(void)
{
	static int s_err = 1;

	if (s_err > 0) {
		/* Starts the CYW43, BTstack on it (btstack_cyw43_init()), and lwIP */
		s_err = cyw43_arch_init();
		if (s_err)
			tlog_alert(LogSub_Wifi, "CYW43 setup failed (%d)", s_err);
	}
	return !s_err;
}

/* The restart buttons (init.h), set up by pico_init() */
static const unsigned int RESTART_PINS[] = { BTN_PREV_PIN, BTN_NEXT_PIN, BTN_BACK_PIN };

static void init_restart_buttons(void)
{
	for (unsigned int pin : RESTART_PINS) {
		gpio_init(pin);
		gpio_pull_up(pin);
	}
}

bool restart_buttons_held(void)
{
	for (unsigned int pin : RESTART_PINS)
		if (gpio_get(pin))
			return false;
	return true;
}

/* The menu buttons (init.h): to ground, with the pads' pull-ups */
static void add_button(unsigned int pin, Tdl::EventReceiver *target, uint32_t ev,
		       uint32_t up_ev = 0, uint32_t long_ev = 0, bool repeat = false)
{
	gpio_init(pin);
	gpio_pull_up(pin);
	(new Tdl::PolledEventGpio(Tdl::GPIOPinRP2040(pin), false, target, ev, up_ev,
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

void restart(void)
{
	watchdog_reboot(0, 0, 0);
	for (;;)
		;
}

void power_configure(Adb::Power *power)
{
	power->configure(ADB_PSW_TX_PIN, ADB_PSW_RX_PIN, ADB_5V_SENSE_PIN,
			 (ADB_5V_R_TOP + ADB_5V_R_BOTTOM) / ADB_5V_R_BOTTOM);
}

/* Logs U4's fault output on the console when it changes, nothing more
 * for now
 */
class UsbPowerWatch : public Tdl::Poller {
public:
	UsbPowerWatch() : m_fault(false) { }

protected:
	void poll()
	{
		bool fault = !gpio_get(USB_HOST_FLT_PIN);

		if (fault == m_fault)
			return;
		m_fault = fault;
		if (fault)
			tlog_alert(LogSub_Usb, "host power: fault (over-current or "
				   "over-temperature)");
		else
			tlog_info(LogSub_Usb, "host power: fault cleared");
	}

private:
	bool		m_fault;
};

/* Power the USB host sockets (J9, J14) and watch for faults, on the
 * default loop
 *
 * TODO: delay turning it on a bit, so that USB, Bluetooth and Wi-Fi
 * don't all power up at once (inrush).
 */
static void init_usb_power(void)
{
	/* R33 pulls the fault output up, so no pad pull */
	gpio_init(USB_HOST_FLT_PIN);
	gpio_disable_pulls(USB_HOST_FLT_PIN);
	(new UsbPowerWatch())->attach();

	gpio_init(USB_HOST_PWR_PIN);
	gpio_put(USB_HOST_PWR_PIN, true);
	gpio_set_dir(USB_HOST_PWR_PIN, true);
}

/* The settings: one sector per bank, just below Bluetooth's storage
 * (which leaves the last sector free on the RP2350); the program must end
 * before them
 */
#define SETTINGS_SIZE		(2 * Tdl::FlashRP2040::bank_base_size())
#define SETTINGS_OFFSET		(PICO_FLASH_BANK_STORAGE_OFFSET - SETTINGS_SIZE)

extern char __flash_binary_end;

Tdl::Flash *settings_flash(void)
{
	if ((uintptr_t)&__flash_binary_end > XIP_BASE + SETTINGS_OFFSET)
		tb_panic("the program runs into the settings' flash");
	return new Tdl::FlashRP2040(SETTINGS_OFFSET, SETTINGS_SIZE);
}

void factory_reset(void)
{
	Tdl::FlashRP2040 settings(SETTINGS_OFFSET, SETTINGS_SIZE);
	Tdl::FlashRP2040 bt(PICO_FLASH_BANK_STORAGE_OFFSET, PICO_FLASH_BANK_TOTAL_SIZE);

	tlog_alert(LogSub_Sys, "factory reset: erasing the settings and Bluetooth's storage");
	stdio_flush();
	settings.erase(0, settings.size());
	bt.erase(0, bt.size());
	restart();
}

/* How long the console is given to send its last lines (USB needs
 * interrupts)
 */
#define PANIC_FLUSH_MS		100

void panic_halt(void)
{
	unsigned int held = 0;

	stdio_flush();
	busy_wait_ms(PANIC_FLUSH_MS);
	save_and_disable_interrupts();
	for (;;) {
		held = restart_buttons_held() ? held + 1 : 0;
		if (held >= RESTART_HOLD_MS)
			restart();
		busy_wait_ms(1);
	}
}

Tdl::Display *pico_init(void)
{
	init_restart_buttons();
#if TALKBOX_USB_HOST_PIO
	/* USB in PIO needs a multiple of 48 MHz (Pico-PIO-USB) */
	if (!set_sys_clock_khz(120000, false))
		panic_halt();
#endif
	stdio_init_all();

#if WAIT_FOR_CONSOLE
	while (!stdio_usb_connected()) {
		sleep_ms(100);
	}
	printf("Press any key to start...\n");
	getchar();
#endif

	init_usb_power();
	Tdl::Display *disp = init_display();

	return disp;
}
