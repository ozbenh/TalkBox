#ifndef __UI_H
#define __UI_H

#include "tdl_display.h"
#include "tdl_event.h"

namespace Tdl {
	class KVStore;
	class INA226;
};

namespace Adb {
	class Power;
};

namespace Net {
	class Manager;
};

/* settings: where the UI's are kept (the text font, as 'FONT') */
void init_ui(Tdl::Display *disp, Tdl::KVStore *settings);

/* Where the buttons send their events */
Tdl::EventReceiver *ui_events(void);

/* The bomb (panic.h): the message under a bomb, if there is a display */
void ui_panic(const char *msg);

/* What 'p' on the console does (adb_power.h) */
void ui_set_power_key(void (*fn)(void));

/* Tell the Info page where to read ADB's +5 V, and the current TalkBox draws from it
 * (monitor is nullptr without U6)
 */
void ui_set_power(const Adb::Power *power, Tdl::INA226 *monitor);

/* Set what '!' on the console does (core1_guard.h's test) */
void ui_set_fault_test(void (*fn)(void));

/* TEMPORARY: what 'i' on the console does: turn the NAT's server info filter on or off
 * (net/appletalk/nat.h)
 */
void ui_set_at_info_filter(void (*fn)(void));

/* Tell Menu > LocalTalk what runs the cable's mode */
void ui_set_net(Net::Manager *net);


#endif /* __UI_H */
