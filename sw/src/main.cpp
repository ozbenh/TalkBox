#include <stdio.h>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_kvstore.h"

#include "init.h"
#include "log_subsystems.h"
#include "bt.h"
#include "ui.h"
#include "core1.h"
#include "hid2adb.h"
#include "adb_power.h"
#include "adb_recorder.h"
#include "net/localtalk/log.h"
#include "net/localtalk/engine.h"
#include "net/wifi.h"
#include "net/manager.h"
#include "net/appletalk/eth_port.h"
#include "net/appletalk/cable_port.h"
#include "net/appletalk/nat.h"
#include "net/appletalk/eth_dev.h"
#include "panic.h"
#if TALKBOX_USB_HOST_PIO
#include "usb_host.h"
#endif

static Core1 *s_core1;

/* Give Bluetooth its pace (bt.h) from Wi-Fi's settings: fast while Wi-Fi is off, slow
 * while Favor Wifi is on, and balanced otherwise. It polls them, since Wi-Fi's events
 * go to the UI.
 */
class RadioPace : public Tdl::Poller {
public:
	RadioPace() : m_pace(Bt::PACE_BALANCED) { }

	virtual void	poll()
	{
		Bt::Pace pace = !Wifi::enabled() ? Bt::PACE_FAST :
				Wifi::favor_wifi() ? Bt::PACE_SLOW : Bt::PACE_BALANCED;

		if (pace == m_pace)
			return;
		tlog_info(LogSub_Bt, "pace from Wi-Fi: %s, Favor Wifi %s, state %d",
			  Wifi::enabled() ? "on" : "off", Wifi::favor_wifi() ? "on" : "off",
			  (int)Wifi::state());
		m_pace = pace;
		Bt::set_pace(pace);
	}

private:
	Bt::Pace	m_pace;
};

static Adb::Power *s_power;

/* 'p' on the console */
static void power_key(void)
{
	s_power->press();
}

/* '!' on the console makes core 1 read flash (core1_guard.h) */
static void fault_test(void)
{
	s_core1->fault_test();
}

/* EtherTalk mode's NAT, for 'i' on the console */
static At::Nat *s_nat;

/* TEMPORARY: 'i' on the console turns the NAT's server info filter (nat.h) on or off,
 * until it is a setting
 */
static void at_info_filter(void)
{
	s_nat->set_info_filter(!s_nat->info_filter());
	tlog_info(LogSub_Nat, "the server info filter is %s", s_nat->info_filter() ? "on" : "off");
}

static int app_main(int argc, char **argv)
{
	/* The main loop's pollers: the first loop is the default one */
	Tdl::PollLoop loop;

	log_start(&loop);

#ifdef SIM
	Tdl::Display *disp = sim_init();
#else
	Tdl::Display *disp = pico_init();
#endif
	/* ADB on core 1, and core 0's side of it. Before Bluetooth, which
	 * writes flash: core 1 must be set up by then (core1_guard.h)
	 */
	s_core1 = core1_launch();
	(new Core1Watch())->attach(&loop);
	(new RestartWatch())->attach(&loop);
	(new Adb::Log(&s_core1->engine))->attach(&loop);
	s_power = new Adb::Power(&s_core1->keyboard, &s_core1->engine);
	power_configure(s_power);
	panic_set_power(s_power);
	s_power->attach(&loop);
	/* LocalTalk: what arrives, on the console */
	(new Lt::Log(Lt::engine()))->attach(&loop);

	/* The keyboards and mice, USB, Bluetooth and the simulator's window,
	 * to the ADB devices. Each bus adds its HID devices to the manager
	 * (hid_manager.h) as it starts.
	 */
	HidManager::init(&loop);
	(new Hid2Adb(&s_core1->keyboard, &s_core1->mouse))->attach(&loop);
#ifdef SIM
	sim_adb_hid();
	sim_usb_host();
#endif
#if TALKBOX_USB_HOST_PIO
	/* The USB host must start BEFORE Bluetooth. It needs a whole PIO
	 * block, block 2 (ADB has block 0, LocalTalk block 1). The CYW43
	 * driver, started by Bt::init(), puts its SPI program in the
	 * HIGHEST block with a free state machine and room for it
	 * (pio_claim_free_sm_and_add_program_for_gpio_range() counts
	 * down): with block 2 still empty it would take it, and PIO-USB
	 * would then panic claiming its state machines. With PIO-USB
	 * there first, the CYW43 lands in block 1, next to LocalTalk.
	 */
	if (!UsbHost::init(&loop))
		tlog_alert(LogSub_Usb, "no USB host");
#endif
	/* The settings kept in flash */
	Tdl::KVStore *settings = new Tdl::KVStore(settings_flash());
	if (!settings->valid())
		tlog_alert(LogSub_Sys, "settings: no usable flash region");
	if (!Bt::init(&loop, settings))
		tlog_alert(LogSub_Bt, "no Bluetooth");
	if (!Wifi::init(&loop, settings))
		tlog_alert(LogSub_Wifi, "no Wi-Fi");
	(new RadioPace())->attach(&loop);
	/* EtherTalk mode's parts: the AppleTalk ports on Wi-Fi and on the cable, and
	 * the NAT between them. The LocalTalk mode starts them (net/manager.h).
	 */
	At::EthPort *at_port = new At::EthPort();
	at_port->attach(&loop);
	At::CablePort *cable_port = new At::CablePort(Lt::engine(), at_port->info(),
						      at_port->routes(), at_port->zones());
	cable_port->attach(&loop);
	s_nat = new At::Nat(Lt::engine(), at_port->aarp(), at_port->info(), at_port->routes(),
			    cable_port);
	at_port->set_nat(s_nat);
	cable_port->set_nat(s_nat);
	s_nat->attach(&loop);
	Net::Manager *net = new Net::Manager(settings, Lt::engine(), at_port, cable_port,
					     s_nat);
	net->attach(&loop);

	if (disp)
		init_ui(disp, settings);
	else
		tlog_alert(LogSub_Ui, "no display");
	ui_set_power_key(power_key);
	ui_set_power(s_power, power_monitor());
	ui_set_fault_test(fault_test);
	ui_set_net(net);
	ui_set_at_info_filter(at_info_filter);
	if (disp)
		init_buttons(ui_events());

	while (true) {
		loop.poll();
#ifdef SIM
		sim_poll();
#endif
	}
}

int main(int argc, char **argv)
{
	return Tdl::run(app_main, argc, argv);
}
