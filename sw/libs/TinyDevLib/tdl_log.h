#ifndef _TDL_LOG_H
#define _TDL_LOG_H

/*
 * The log: lines from the application's subsystems, each with a level, kept in a ring
 * (tdl_shared_ring.h) for readers in the poll loop to show: the console, a menu.
 *
 * The application names its subsystems at init(): a subsystem is a small number, an index in
 * that list. Each has a level, and its lines show at that level and the ones above it: ALERT,
 * then INFO, then DEBUG. All start at INFO.
 *
 * A line is logged with tlog_alert(), tlog_info() or tlog_debug(): the subsystem, then a format
 * and its arguments as for printf(), one call per line, with no newline. The macros compare
 * the line's level with the subsystem's first, inline, so a line that doesn't show costs a
 * load and a compare, and its arguments aren't evaluated. Before init(), nothing shows.
 *
 * write() formats the text on the caller's stack, at most TEXT_MAX bytes (the rest is cut),
 * then adds it to the ring with the time and the subsystem: safe from any context, interrupts
 * and the other core included. The ring keeps the newest entries: when it is full, the oldest
 * go. If the oldest is still being written, the new one goes instead (tdl_shared_ring.h).
 *
 * A Reader formats the entries as lines, "[nat]    1647.406 the text\n", with the time in ms
 * since boot. A reader that fell behind gets "[log] 12 entries lost\n" where the gap is, and
 * "[log] 3 new entries lost\n" when the ring refused new ones. Printer is a reader that prints
 * to stdout from the poll loop.
 */

#include <cstdint>
#include <cstdio>

#include "tdl_common.h"
#include "tdl_poll.h"
#include "tdl_shared_ring.h"

namespace Tdl {

	namespace Log {

		enum Level : uint8_t {
			Level_Off	= 0,	/* for a subsystem: show nothing */
			Level_Alert	= 1,
			Level_Info	= 2,
			Level_Debug	= 3,
		};

		static const unsigned int SUBSYSTEMS_MAX = 32;
		/* The longest text, and the longest line a Reader makes from it */
		static const unsigned int TEXT_MAX = 160;
		static const unsigned int LINE_MAX_LEN = TEXT_MAX + 32;

		/* Each subsystem's level, for the macros */
		extern uint8_t g_level[SUBSYSTEMS_MAX];

		/* Whether sub's lines at level show: for a line built in several steps, to
		 * skip the work when it doesn't
		 */
		static inline bool shows(unsigned int sub, Level level)
		{
			return level <= g_level[sub];
		}

		/* Start the log, with count subsystems named in names (which stay valid), and
		 * the ring in buf, of size bytes (tdl_shared_ring.h)
		 */
		void		init(const char *const *names, unsigned int count, void *buf,
				     unsigned int size);

		unsigned int	subsystems();
		const char *	name(unsigned int sub);
		void		set_level(unsigned int sub, Level level);
		Level		level(unsigned int sub);

		/* Add a line, from the macros below */
		void		write(unsigned int sub, Level level, const char *fmt, ...)
				__attribute__((format(printf, 3, 4)));

		/* Add a line with time, in us since boot, as its time: for an event recorded
		 * earlier, logged from the poll loop. With shows() first, as the macros do.
		 */
		void		write_at(uint64_t time, unsigned int sub, Level level,
					 const char *fmt, ...)
				__attribute__((format(printf, 4, 5)));

		/* What an entry holds before its text */
		struct Entry {
			uint64_t	time;	/* in us since boot */
			uint8_t		sub;
			uint8_t		level;
			uint8_t		pad[2];
		};

		/* The entries, as lines, from the oldest one in the ring or from now on */
		class Reader {
		public:
			Reader(bool from_oldest);

			/* Write the next line into buf, of size bytes, and return its
			 * length, or 0 if there is none yet. A line that doesn't fit is cut,
			 * and still ends with its newline.
			 */
			unsigned int	next(char *buf, unsigned int size);

		private:
			unsigned int	format(char *buf, unsigned int size);

			SharedRing::Cursor	m_cursor;
			uint32_t		m_lost;
			uint32_t		m_refused;	/* the ring's, last shown */
			int			m_len;		/* an entry read, not shown yet */
			struct {
				Entry	e;
				char	text[TEXT_MAX];
			} m_rec;
		};

		/* Print the lines to stdout from the poll loop, at most LINES_PER_POLL each poll.
		 * room() says how many bytes stdout takes now without blocking: a subclass
		 * returns its port's space, the default has no limit. A line waits until it all
		 * fits.
		 */
		class Printer : public Poller {
		public:
			static const unsigned int LINES_PER_POLL = 8;

			Printer() : m_reader(true), m_len(0) { }

			virtual void	poll() override;

			/* Print every line left now, without waiting for room: for a panic,
			 * when the loop won't run again
			 */
			void		flush();

		protected:
			virtual unsigned int	room()	{ return ~0u; }

		private:
			Reader		m_reader;
			char		m_line[LINE_MAX_LEN];
			unsigned int	m_len;	/* a line waiting for room */
		};
	}
}

#define TDL_LOG(sub, lvl, ...)							\
	do {									\
		if (::Tdl::Log::shows((sub), (lvl)))				\
			::Tdl::Log::write((sub), (lvl), __VA_ARGS__);		\
	} while (0)

#define tlog_alert(sub, ...)	TDL_LOG(sub, ::Tdl::Log::Level_Alert, __VA_ARGS__)
#define tlog_info(sub, ...)	TDL_LOG(sub, ::Tdl::Log::Level_Info, __VA_ARGS__)
#define tlog_debug(sub, ...)	TDL_LOG(sub, ::Tdl::Log::Level_Debug, __VA_ARGS__)

#endif /* _TDL_LOG_H */
