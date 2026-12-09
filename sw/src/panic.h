#ifndef __PANIC_H
#define __PANIC_H

/*
 * Fatal errors: the bomb, as the Mac's system error.
 *
 * tb_panic(msg), for fatal errors, from either core. On core 0: it stops
 * core 1 (the ADB line released), prints the message on the console,
 * shows it on the display with a bomb, then stops core 0 too:
 * interrupts off, so no more Bluetooth or Wi-Fi. Only the buttons are
 * watched: Prev, Next and Back held together restart the box. On core 1:
 * it posts the message in core 1's mailbox and spins (core1_guard.h);
 * core 0 then bombs, as for a fault there. It runs from RAM, for core 1.
 *
 * TB_ASSERT(cond): tb_panic() with the condition, file and line when
 * cond is false. TalkBox's own: TinyDevLib has TDL_ASSERT.
 *
 * Core1Watch: a poller on core 0's loop that bombs when core 1 posted a
 * bomb.
 *
 * RestartWatch: a poller on core 0's loop, a human watchdog: Prev, Next
 * and Back held together restart the box at any time, as on the bomb's
 * screen (init.h). Only while core 0's loop runs, for now.
 */

#include "tdl_common.h"
#include "tdl_poll.h"

[[noreturn]] void tb_panic(const char *msg);

/* Give the bomb the power key, which it lets go of before it stops core 0 */
namespace Adb {
	class Power;
};
void panic_set_power(Adb::Power *power);

#define TB_STR_(x)	#x
#define TB_STR(x)	TB_STR_(x)
#define TB_ASSERT(cond)							\
	do {								\
		if (!(cond))						\
			tb_panic("assertion failed: " #cond " ("	\
				 __FILE_NAME__ ":" TB_STR(__LINE__) ")"); \
	} while (0)

class Core1Watch : public Tdl::Poller {
public:
	virtual void	poll();
};

class RestartWatch : public Tdl::Poller {
public:
	RestartWatch() : m_held(false) { }
	virtual void	poll();

private:
	bool		m_held;
	Tdl::TimeStamp	m_since;
};

#endif /* __PANIC_H */
