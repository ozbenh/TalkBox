#ifndef __LOG_SUBSYSTEMS_H
#define __LOG_SUBSYSTEMS_H

/*
 * TalkBox's subsystems in the log (tdl_log.h): each has its own level, and its name in front
 * of its lines.
 */

#include "tdl_log.h"

enum LogSub : unsigned int {
	LogSub_Sys,	/* boot, settings, power */
	LogSub_Adb,
	LogSub_Usb,
	LogSub_Bt,
	LogSub_Wifi,
	LogSub_Net,	/* the network manager, echo, the LToUDP bridge */
	LogSub_Lt,	/* LocalTalk */
	LogSub_At,	/* AppleTalk: the ports and the router */
	LogSub_Nat,
	LogSub_Ui,
	LogSub_Count
};

/* Start the log, and its printer in loop. Call it first thing at boot. */
void log_start(Tdl::PollLoop *loop);

/* Print what the log holds that the console hasn't shown yet, at once: for a panic */
void log_flush();

/* Need a decision on UI: '1', '2' and '3' on the console set every
 * subsystem's level to ALERT, INFO and DEBUG
 */
void log_set_all(Tdl::Log::Level level);

#endif /* __LOG_SUBSYSTEMS_H */
