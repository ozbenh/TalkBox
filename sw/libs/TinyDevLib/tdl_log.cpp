/*
 * The log (tdl_log.h)
 */
#include <cstdarg>
#include <cstring>
#include <new>

#include "tdl_log.h"

using namespace Tdl;

namespace Tdl {

	namespace Log {

		uint8_t g_level[SUBSYSTEMS_MAX];

		static const char *const *s_names;
		static unsigned int s_count;
		static SharedRing *s_ring;
		alignas(SharedRing) static uint8_t s_ring_mem[sizeof(SharedRing)];

		void init(const char *const *names, unsigned int count, void *buf, unsigned int size)
		{
			TDL_ASSERT(count <= SUBSYSTEMS_MAX && !s_ring);
			s_names = names;
			s_count = count;
			/* Made here, not as a static object: its spinlock is claimed from the
			 * SDK, which must be up
			 */
			s_ring = new (s_ring_mem) SharedRing(buf, size);
			for (unsigned int i = 0; i < count; i++)
				g_level[i] = Level_Info;
		}

		unsigned int subsystems()
		{
			return s_count;
		}

		const char *name(unsigned int sub)
		{
			return sub < s_count ? s_names[sub] : "?";
		}

		void set_level(unsigned int sub, Level level)
		{
			if (sub < s_count)
				g_level[sub] = level;
		}

		Level level(unsigned int sub)
		{
			return sub < s_count ? (Level)g_level[sub] : Level_Off;
		}

		static void vwrite_at(uint64_t time, unsigned int sub, Level level,
				      const char *fmt, va_list ap)
		{
			char text[TEXT_MAX + 1];
			Entry e = { time, (uint8_t)sub, level, { 0, 0 } };
			int len;

			if (!s_ring)
				return;
			len = vsnprintf(text, sizeof(text), fmt, ap);
			if (len < 0)
				return;
			if (len > (int)TEXT_MAX)
				len = TEXT_MAX;
			s_ring->push(&e, sizeof(e), text, len);
		}

		void write(unsigned int sub, Level level, const char *fmt, ...)
		{
			va_list ap;

			va_start(ap, fmt);
			vwrite_at(TimeStamp::now().get_us(), sub, level, fmt, ap);
			va_end(ap);
		}

		void write_at(uint64_t time, unsigned int sub, Level level, const char *fmt, ...)
		{
			va_list ap;

			va_start(ap, fmt);
			vwrite_at(time, sub, level, fmt, ap);
			va_end(ap);
		}

		Reader::Reader(bool from_oldest) : m_cursor(), m_lost(0), m_refused(0), m_len(-1)
		{
			if (!s_ring)
				return;
			if (from_oldest)
				s_ring->cursor_head(&m_cursor);
			else
				s_ring->cursor_tail(&m_cursor);
			m_refused = s_ring->refused();
		}

		/* Return what snprintf() wrote into buf of size, cut to fit, and ending with
		 * a newline even when cut
		 */
		static unsigned int fit(char *buf, unsigned int size, int n)
		{
			if (n < 0)
				return 0;
			if ((unsigned int)n < size)
				return n;
			buf[size - 2] = '\n';
			return size - 1;
		}

		/* Write the entry in m_rec as a line */
		unsigned int Reader::format(char *buf, unsigned int size)
		{
			char tag[16];
			uint64_t ms = m_rec.e.time / 1000;
			unsigned int len = (unsigned int)m_len;

			if (len < sizeof(Entry))
				return 0;
			len -= sizeof(Entry);
			if (len > TEXT_MAX)
				len = TEXT_MAX;
			snprintf(tag, sizeof(tag), "[%s]", name(m_rec.e.sub));
			return fit(buf, size, snprintf(buf, size, "%-8s %7lu.%03u %.*s\n", tag,
						       (unsigned long)ms,
						       (unsigned int)(m_rec.e.time % 1000),
						       (int)len, m_rec.text));
		}

		unsigned int Reader::next(char *buf, unsigned int size)
		{
			uint32_t refused;
			unsigned int n;

			if (!s_ring || size < 2)
				return 0;

			refused = s_ring->refused();
			if (refused != m_refused) {
				n = fit(buf, size, snprintf(buf, size, "[log] %lu new entries lost\n",
							    (unsigned long)(refused - m_refused)));
				m_refused = refused;
				return n;
			}

			if (m_len < 0)
				m_len = s_ring->read(&m_cursor, &m_rec, sizeof(m_rec), &m_lost);

			/* The gap first: the entry read waits for the next call */
			if (m_lost) {
				n = fit(buf, size, snprintf(buf, size, "[log] %lu entries lost\n",
							    (unsigned long)m_lost));
				m_lost = 0;
				return n;
			}
			if (m_len < 0)
				return 0;
			n = format(buf, size);
			m_len = -1;
			return n;
		}

		void Printer::poll()
		{
			for (unsigned int i = 0; i < LINES_PER_POLL; i++) {
				if (!m_len)
					m_len = m_reader.next(m_line, sizeof(m_line));
				if (!m_len || room() < m_len)
					return;
				printf("%.*s", (int)m_len, m_line);
				m_len = 0;
			}
		}

		void Printer::flush()
		{
			do {
				if (m_len)
					printf("%.*s", (int)m_len, m_line);
				m_len = m_reader.next(m_line, sizeof(m_line));
			} while (m_len);
		}
	}
}
