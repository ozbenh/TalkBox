/*
 * Wi-Fi without the radio: the saved networks (net/wifi_known.h) in a
 * KVStore on a file, and the simulator's fake (sim/wifi_sim.cpp), as the
 * pages drive it.
 *
 * - The list keeps the networks most recently joined first, saves a
 *   network again in its own slot, drops the oldest when full, forgets,
 *   and reads back the same from flash. From a scan, it picks the network
 *   joined last if found, else the strongest saved one.
 * - The fake turns on, scans, fails to join with a wrong key or an
 *   unknown SSID, joins, gets an address, saves the network, and joins
 *   it again on its own when turned off and on.
 * - The countries: Worldwide first, the others in alphabetical order, found
 *   by their two letters. The fake has none until one is chosen, then keeps
 *   its two letters in the settings, as it keeps Favor Wifi.
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_timer.h"
#include "tdl_flash_linux.h"
#include "tdl_kvstore.h"

#include "events.h"
#include "net/wifi.h"
#include "net/wifi_known.h"

#include "check.h"

static std::string flash_path(const char *name)
{
	std::string p = std::string("/var/tmp/talkbox-test-") + name + ".bin";

	unlink(p.c_str());
	return p;
}

static std::vector<std::string> names(const Wifi::KnownList *k)
{
	std::vector<std::string> out;

	for (unsigned int i = 0; i < k->count(); i++)
		out.push_back(k->info(i)->ssid);
	return out;
}

static void test_known()
{
	std::string path = flash_path("known");
	Tdl::FlashLinux flash(path.c_str(), 2 * Tdl::FlashLinux::bank_base_size());
	Tdl::KVStore kv(&flash);
	Wifi::KnownList k;
	typedef std::vector<std::string> L;

	CHECK(kv.valid());
	k.load(&kv);
	CHECK(k.count() == 0);
	k.save("A", "ka", Wifi::Security_Secured);
	k.save("B", "", Wifi::Security_Open);
	k.save("C", "kc", Wifi::Security_Secured);
	CHECK(names(&k) == L({ "C", "B", "A" }));
	k.save("A", "ka2", Wifi::Security_Secured);
	CHECK(names(&k) == L({ "A", "C", "B" }));
	CHECK(!strcmp(k.key(0), "ka2") && k.info(0)->security == Wifi::Security_Secured);
	CHECK(k.find("B") == 2 && k.info(2)->security == Wifi::Security_Open && k.find("Z") < 0);
	k.forget(1);
	CHECK(names(&k) == L({ "A", "B" }));

	/* From a scan: A, joined last, wherever it is and however weak, the stronger of
	 * its two access points; without A, the strongest saved one; none saved, none
	 */
	Wifi::Network scan[] = {
		{ "X", Wifi::Security_Open, -30, 1, false },
		{ "B", Wifi::Security_Open, -40, 6, true },
		{ "A", Wifi::Security_Secured, -80, 11, true },
		{ "A", Wifi::Security_Secured, -70, 1, true },
	};

	CHECK(k.choose(scan, 4) == 3);
	CHECK(k.choose(scan, 2) == 1);
	CHECK(k.choose(scan, 1) == -1 && k.choose(scan, 0) == -1);

	Wifi::KnownList again;
	again.load(&kv);
	CHECK(names(&again) == L({ "A", "B" }) && !strcmp(again.key(0), "ka2"));

	/* Full: the oldest, B, goes */
	for (int i = 0; i < 7; i++) {
		char n[8];
		snprintf(n, sizeof(n), "N%d", i);
		again.save(n, "k", Wifi::Security_Secured);
	}
	CHECK(again.count() == Wifi::KNOWN_MAX && again.find("B") < 0 && again.find("A") == 7);

	Wifi::KnownList third;
	third.load(&kv);
	CHECK(names(&third) == names(&again));
	printf("  saved networks: %u kept, newest first, read back the same; from a scan, "
	       "the one joined last, else the strongest\n", third.count());
}

struct Events : public Tdl::EventReceiver {
	std::vector<uint32_t> types;

	bool event(const Tdl::event_t &ev)
	{
		types.push_back(ev.type);
		return true;
	}

	bool got(uint32_t type) const
	{
		for (uint32_t t : types)
			if (t == type)
				return true;
		return false;
	}
};

/* Poll until done() or for ms at most */
template <class F> static bool run_until(Tdl::PollLoop *loop, F done, unsigned int ms)
{
	Tdl::TimeStamp end = Tdl::TimeStamp::timeout_ms(ms);

	while (!done() && !end.reached()) {
		loop->poll();
		usleep(1000);
	}
	return done();
}

static void test_fake()
{
	std::string path = flash_path("fake");
	Tdl::FlashLinux flash(path.c_str(), 2 * Tdl::FlashLinux::bank_base_size());
	Tdl::KVStore kv(&flash);
	Tdl::PollLoop loop;
	Events ev;

	CHECK(Wifi::init(&loop, &kv));
	Wifi::set_event_target(&ev);
	CHECK(Wifi::state() == Wifi::State_Off && !Wifi::enabled());

	/* On: a scan, nothing saved to join */
	Wifi::set_enabled(true);
	CHECK(run_until(&loop, [] { return !Wifi::scanning(); }, 5000));
	CHECK(Wifi::state() == Wifi::State_Idle && Wifi::found_count() == 6);
	CHECK(ev.got(WIFI_EV_FOUND_NEW) && ev.got(WIFI_EV_SCAN_DONE));

	Wifi::join("TalkBox Lab", "wrong", Wifi::Security_Secured);
	CHECK(Wifi::state() == Wifi::State_Joining);
	CHECK(run_until(&loop, [] { return Wifi::state() == Wifi::State_Failed; }, 3000));
	CHECK(!strcmp(Wifi::error(), "Wrong key"));
	Wifi::join("Nowhere", "", Wifi::Security_Open);
	CHECK(run_until(&loop, [] { return Wifi::state() == Wifi::State_Failed; }, 3000));
	CHECK(!strcmp(Wifi::error(), "Not found") && Wifi::known_count() == 0);

	Wifi::join("TalkBox Lab", "secret", Wifi::Security_Secured);
	CHECK(run_until(&loop, [] { return Wifi::state() == Wifi::State_Up; }, 4000));
	CHECK(Wifi::address() == (10 | 42u << 24) && Wifi::bars() == 3);
	CHECK(Wifi::known_count() == 1 && !strcmp(Wifi::known_info(0)->ssid, "TalkBox Lab"));
	CHECK(!strcmp(Wifi::current()->ssid, "TalkBox Lab") && ev.got(WIFI_EV_KNOWN));

	/* Off, then on: it joins the saved network by itself */
	Wifi::set_enabled(false);
	CHECK(Wifi::state() == Wifi::State_Off && Wifi::address() == 0);
	Wifi::set_enabled(true);
	CHECK(run_until(&loop, [] { return Wifi::state() == Wifi::State_Up; }, 8000));
	CHECK(!strcmp(Wifi::current()->ssid, "TalkBox Lab"));

	/* The setting stays */
	uint8_t on = 0;
	CHECK(kv.get(Wifi::SETTING_ON, &on, 1) == 1 && on == 1);
	Wifi::forget(0);
	CHECK(Wifi::known_count() == 0);

	/* The countries, and the one chosen */
	const char *const *countries = Wifi::country_names();

	CHECK(!strcmp(countries[0], "Worldwide") && !strcmp(Wifi::country_code(0), "XX"));
	for (unsigned int i = 2; i < Wifi::country_count(); i++)
		CHECK(strcmp(countries[i - 1], countries[i]) < 0);
	CHECK(Wifi::country_find("ZZ") == Wifi::COUNTRY_NONE);

	unsigned int au = Wifi::country_find("AU");
	char code[2];

	CHECK(au != Wifi::COUNTRY_NONE && !strcmp(countries[au], "Australia"));
	CHECK(Wifi::country() == Wifi::COUNTRY_NONE);
	CHECK(kv.get(Wifi::SETTING_COUNTRY, code, 2) < 0);
	Wifi::set_country(au);
	CHECK(Wifi::country() == au);
	CHECK(kv.get(Wifi::SETTING_COUNTRY, code, 2) == 2 && code[0] == 'A' && code[1] == 'U');

	/* Favor Wifi */
	CHECK(!Wifi::favor_wifi());
	Wifi::set_favor_wifi(true);
	CHECK(Wifi::favor_wifi() && kv.get(Wifi::SETTING_FAVOR_WIFI, &on, 1) == 1 && on == 1);

	Wifi::set_event_target(nullptr);
	printf("  the fake: scan, wrong key, not found, joined, joined again after off and on\n");
	printf("  %u countries, Australia kept as AU, Favor Wifi kept\n", Wifi::country_count());
}

int main()
{
	test_known();
	test_fake();
	return test_result();
}
