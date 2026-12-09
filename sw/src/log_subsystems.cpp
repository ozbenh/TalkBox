/*
 * TalkBox's subsystems in the log (log_subsystems.h)
 */
#include "log_subsystems.h"

static const char *const s_names[LogSub_Count] = {
	"sys", "adb", "usb", "bt", "wifi", "net", "lt", "at", "nat", "ui",
};

/* About 250 lines of 50 characters */
alignas(4) static uint8_t s_ring[16384];

static Tdl::Log::Printer *s_printer;

void log_start(Tdl::PollLoop *loop)
{
	Tdl::Log::init(s_names, LogSub_Count, s_ring, sizeof(s_ring));
	s_printer = new Tdl::Log::Printer();
	s_printer->attach(loop);
}

void log_flush()
{
	if (s_printer)
		s_printer->flush();
}

void log_set_all(Tdl::Log::Level level)
{
	static const char *const names[] = { "off", "alert", "info", "debug" };

	for (unsigned int i = 0; i < LogSub_Count; i++)
		Tdl::Log::set_level(i, level);
	tlog_alert(LogSub_Sys, "every subsystem at level %s", names[level]);
}
