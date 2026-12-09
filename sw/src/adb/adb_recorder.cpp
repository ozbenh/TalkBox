/*
 * The ADB flight recorder's decoder and the live log (adb_recorder.h)
 */
#include <cstring>

#include "tdl_common.h"
#include "tdl_timer.h"

#include "log_subsystems.h"

#include "adb_engine.h"
#include "adb_recorder.h"

namespace Adb {

#if ADB_RECORDER
	/* A line: a label, and up to 8 bytes of a frame (64 characters) */
#define LINE_LEN		128
	static const char *const STATE_NAMES[] = {
		"wait-att", "sync", "command", "after-cmd", "listen-data", "own-reply", "other",
		"reset",
	};

	static const char *const WHY_NAMES[] = {
		"idle", "attention", "odd low", "bad bit", "stop bit", "deadline", "sync",
	};

	static const char *state_name(unsigned int state)
	{
		return state < sizeof(STATE_NAMES) / sizeof(STATE_NAMES[0]) ? STATE_NAMES[state] :
		       "?";
	}

	static const char *why_name(unsigned int why)
	{
		return why < sizeof(WHY_NAMES) / sizeof(WHY_NAMES[0]) ? WHY_NAMES[why] : "?";
	}

	/* A command byte, in words */
	static void command_text(uint8_t cmd, char *buf, size_t size)
	{
		unsigned int addr = cmd >> 4, code = cmd & 0xf;

		if (code == 0)
			snprintf(buf, size, "SendReset to %u", addr);
		else if (code == 1)
			snprintf(buf, size, "Flush to %u", addr);
		else if ((code & 0xc) == 0x8)
			snprintf(buf, size, "Listen R%u to %u", code & 3, addr);
		else if ((code & 0xc) == 0xc)
			snprintf(buf, size, "Talk R%u to %u", code & 3, addr);
		else
			snprintf(buf, size, "reserved, to %u", addr);
	}

	/* The bytes of a data frame's bits (start bit, bytes, what is left);
	 * bytes: at most that many. A stop bit alone after them is left out
	 * unless all is wanted
	 */
	static void frame_text(const uint8_t *bits, unsigned int n, char *buf, size_t size,
			       bool all, unsigned int max_bytes = 8)
	{
		size_t at = 0;
		unsigned int bytes = n ? (n - 1) / 8 : 0;

		if (bytes > max_bytes)
			bytes = max_bytes;
		if (!all && n && (n - 1) % 8 == 1)
			n--;

		buf[0] = 0;
		for (unsigned int i = 0; i < bytes && at < size; i++) {
			unsigned int v = 0;
			for (unsigned int j = 0; j < 8; j++) {
				unsigned int b = 1 + 8 * i + j;
				v = v << 1 | ((bits[b / 8] >> (7 - b % 8)) & 1);
			}
			at += snprintf(buf + at, size - at, " %02x", v);
		}
		if (n && (n - 1) % 8 && bytes == (n - 1) / 8 && at < size)
			snprintf(buf + at, size - at, " +%u bit%s", (n - 1) % 8,
				 (n - 1) % 8 > 1 ? "s" : "");
	}

	RecordPlayer::RecordPlayer(const Engine *engine, bool all)
		: m_engine(engine), m_all(all), m_t(0), m_nheld(0), m_cmd(0), m_cmd_bits(0),
		  m_bits(), m_nbits(0), m_frame_state(0), m_frame_told(false),
		  m_frame_collided(false)
	{
	}

	void RecordPlayer::reset()
	{
		*this = RecordPlayer(m_engine, m_all);
		m_t = Tdl::timer_now_us();
	}

	const char *RecordPlayer::dev_name(unsigned int dev) const
	{
		return dev < m_engine->m_count ? m_engine->m_devs[dev]->name() : "?";
	}

	/* A line: the input's in a dump, with its time and state; else, our
	 * devices' log
	 */
	void RecordPlayer::line(FILE *f, unsigned int state, const char *what, bool input)
	{
		if (!m_all && !f) {
			if (Tdl::Log::shows(LogSub_Adb, Tdl::Log::Level_Debug))
				Tdl::Log::write_at(m_t, LogSub_Adb, Tdl::Log::Level_Debug, "%s",
						   what);
		} else if (!m_all)
			fprintf(f, "[adb] %10.3f ms  %s\n", m_t / 1e3, what);
		else if (input)
			fprintf(f, "%12llu us  %-11s %s\n", (unsigned long long)m_t,
				state_name(state), what);
		else
			fprintf(f, "%16s  %-11s   %s\n", "", state_name(state), what);
	}

	/* A data frame is over. In the log, only ours and those to us, if not
	 * told already (a reply sent, a Listen delivered)
	 */
	void RecordPlayer::frame(FILE *f)
	{
		char text[64], what[LINE_LEN];

		frame_text(m_bits, m_nbits, text, sizeof(text), m_all);
		if (m_all) {
			fprintf(f, "%26s data, %u bits:%s\n", "", m_nbits, text);
		} else if (!m_frame_told && (m_frame_state == Engine::State_Talk ||
					     m_frame_state == Engine::State_Listen)) {
			/* After a collision, the reply on the line is another's, or
			 * both
			 */
			snprintf(what, sizeof(what), "%s:%s",
				 m_frame_state == Engine::State_Listen ? "Listen data" :
				 m_frame_collided ? "on the line after the collision" : "sent",
				 text);
			line(f, m_frame_state, what, false);
		}
		memset(m_bits, 0, sizeof(m_bits));
		m_nbits = 0;
		m_frame_told = false;
		m_frame_collided = false;
	}

	/* A stamp, the timer's low 32 bits, whole again: the newest such time
	 * that isn't after now. Entries are read well within the 71.6 minutes it
	 * takes them to wrap.
	 */
	static uint64_t whole_time(uint32_t t)
	{
		uint64_t now = Tdl::timer_now_us();

		return now - (uint32_t)(now - t);
	}

	void RecordPlayer::entry(uint32_t e, FILE *f)
	{
		unsigned int source = (e >> 20) & 0xf;

		if (source == Recorder::REC_EVENT || source == Recorder::REC_TIME_LO ||
		    source == Recorder::REC_TIME_HI) {
			if (m_nheld < sizeof(m_held) / sizeof(m_held[0]))
				m_held[m_nheld++] = e;
			return;
		}
		input(e, f);
		events(f);
	}

	void RecordPlayer::end(FILE *f)
	{
		if (m_nbits)
			frame(f);
		events(f);
	}

	/* An input: a receiver word, the transmitter's result, the alarm */
	void RecordPlayer::input(uint32_t e, FILE *f)
	{
		unsigned int state = e >> 24;
		unsigned int source = (e >> 20) & 0xf;
		uint32_t data = e & 0xfffff;
		char what[LINE_LEN] = "";
		bool cmd_done = false;
		bool data_state = state == Engine::State_Listen || state == Engine::State_Talk ||
				  state == Engine::State_Ignore;

		/* A stamp gives the time of its input */
		bool stamped = false;
		uint32_t lo = 0, hi = 0;
		for (unsigned int j = 0; j < m_nheld; j++) {
			unsigned int s = (m_held[j] >> 20) & 0xf;
			if (s == Recorder::REC_TIME_LO)
				lo = m_held[j] & 0xffff;
			if (s == Recorder::REC_TIME_HI) {
				hi = m_held[j] & 0xffff;
				stamped = true;
			}
		}
		if (stamped)
			m_t = whole_time(hi << 16 | lo);

		/* A data frame is over when its state is */
		if (m_nbits && source == Recorder::REC_RX && !data_state)
			frame(f);

		switch (source) {
		case Recorder::REC_RX: {
			bool no_limit = data >> 18 & 1;
			bool long_word = data >> 17 & 1;
			bool high = data >> 16 & 1;
			uint32_t len = data & 0xffff;

			/* Still words come with a stamp, which also gives the time
			 * after a level not measured: the attention ending an idle
			 * high always has a "still low"
			 */
			if (long_word)
				snprintf(what, sizeof(what), "%s, still", high ? "high" : "low");
			else if (no_limit)
				snprintf(what, sizeof(what), "%s, not measured",
					 high ? "high" : "low");
			else
				snprintf(what, sizeof(what), "%s %u us", high ? "high" : "low",
					 (unsigned int)len);
			if (!stamped)
				m_t += len;
			if (state == Engine::State_Sync) {
				m_cmd = 0;
				m_cmd_bits = 0;
			}
			if (!long_word && !no_limit && !high) {
				/* A low: a bit of the command, or of a data frame */
				bool one = len < Engine::BIT_ONE_MAX;
				if (state == Engine::State_Command && m_cmd_bits < 8) {
					m_cmd = m_cmd << 1 | one;
					cmd_done = ++m_cmd_bits == 8;
				} else if (data_state) {
					if (!m_nbits) {
						m_frame_state = state;
						m_frame_told = false;
					}
					if (m_nbits < 8 * sizeof(m_bits) && one)
						m_bits[m_nbits / 8] |= 0x80 >> (m_nbits % 8);
					m_nbits++;
				}
			}
			if (m_all)
				line(f, state, what, true);
			if (cmd_done && m_all) {
				char c[32];
				command_text(m_cmd, c, sizeof(c));
				fprintf(f, "%26s command %02x: %s\n", "", m_cmd, c);
			}
			return;
		}
		case Recorder::REC_TX: {
			unsigned int y = data & 0xfff, n = data >> 12;
			if (y == 0xfff && !m_all && m_nbits == n &&
			    m_frame_state == Engine::State_Talk) {
				/* All its bits are in already */
				char text[64];
				frame_text(m_bits, m_nbits, text, sizeof(text), false);
				snprintf(what, sizeof(what), "send: reply:%s", text);
				m_frame_told = true;
			} else if (y == 0xfff) {
				snprintf(what, sizeof(what), "reply sent, %u bits", n);
			} else {
				m_frame_collided = true;
				if (n - 1 - y == 0)
					snprintf(what, sizeof(what),
						 "collision in Tlt: another device answered first");
				else
					snprintf(what, sizeof(what),
						 "collision at bit %u of %u: lost, stopped",
						 n - 1 - y, n);
			}
			line(f, state, what, true);
			return;
		}
		case Recorder::REC_ALARM:
			if (data != Engine::Alarm_Deadline && !m_all)
				return;
			snprintf(what, sizeof(what), "alarm: %s",
				 data == Engine::Alarm_SRQ ? "SRQ's end" :
				 data == Engine::Alarm_Deadline ? "reply's deadline" : "none set");
			line(f, state, what, true);
			return;
		default:
			snprintf(what, sizeof(what), "entry %08x", (unsigned int)e);
			line(f, state, what, true);
			return;
		}
	}

	/* The events held, after their input */
	void RecordPlayer::events(FILE *f)
	{
		/* A Talk R0 to us, unanswered, is autopoll with nothing to say */
		bool armed = false;
		for (unsigned int j = 0; j < m_nheld; j++)
			if (((m_held[j] >> 20) & 0xf) == Recorder::REC_EVENT &&
			    ((m_held[j] >> 12) & 0xff) == Engine::Event_Arm)
				armed = true;

		for (unsigned int j = 0; j < m_nheld; j++) {
			unsigned int s = (m_held[j] >> 20) & 0xf;
			unsigned int state = m_held[j] >> 24;
			unsigned int ev = (m_held[j] >> 12) & 0xff;
			unsigned int d = m_held[j] & 0xfff;
			char what[LINE_LEN];

			if (s != Recorder::REC_EVENT)
				continue;
			switch (ev) {
			case Engine::Event_Command: {
				char c[32];
				if (!m_all && (d & 0xf) == 0xc && !armed)
					continue;
				command_text(d & 0xff, c, sizeof(c));
				snprintf(what, sizeof(what), "%s%s (%s)", m_all ? "" : "recv: ", c,
					 dev_name(d >> 8));
				break;
			}
			case Engine::Event_Arm:
				snprintf(what, sizeof(what), "reply armed: %s, Talk R%u, Tlt %u us",
					 dev_name(d >> 9), d >> 7 & 3, (d & 0x7f) * 2);
				break;
			case Engine::Event_SRQ: {
				size_t at = snprintf(what, sizeof(what), "SRQ for");
				for (unsigned int i = 0; i < m_engine->m_count; i++)
					if (d & (1u << i))
						at += snprintf(what + at, sizeof(what) - at, " %s",
							       dev_name(i));
				break;
			}
			case Engine::Event_Cancel:
				snprintf(what, sizeof(what), "reply cancelled: %s", why_name(d));
				break;
			case Engine::Event_LateArm:
				snprintf(what, sizeof(what), "armed too late: not sent");
				break;
			case Engine::Event_SelfCheck:
				snprintf(what, sizeof(what),
					 "self-check: sent, not seen; transmitter off");
				break;
			case Engine::Event_LostWord:
				snprintf(what, sizeof(what), "receiver words lost");
				break;
			case Engine::Event_DecodeError:
				snprintf(what, sizeof(what), "decode error: %s", why_name(d));
				break;
			case Engine::Event_Listen: {
				/* The whole frame is in */
				char text[64];
				frame_text(m_bits, m_nbits, text, sizeof(text), false);
				snprintf(what, sizeof(what), "Listen R%u for %s:%s", d & 3,
					 dev_name(d >> 8), text);
				m_frame_told = true;
				break;
			}
			case Engine::Event_ListenError:
				snprintf(what, sizeof(what), "bad Listen data");
				break;
			case Engine::Event_Reset:
				snprintf(what, sizeof(what), d ? "SendReset" : "bus reset");
				break;
			case Engine::Event_Flush:
				snprintf(what, sizeof(what), "Flush: %s", dev_name(d));
				break;
			case Engine::Event_Bus:
				snprintf(what, sizeof(what), d ? "bus up" : "bus down");
				break;
			case Engine::Event_OddLow:
				snprintf(what, sizeof(what), "low of 1.5 to 2 ms: ignored");
				break;
			default:
				snprintf(what, sizeof(what), "event %u, %u", ev, d);
				break;
			}
			line(f, state, what, false);
		}
		m_nheld = 0;
	}

	void RecordPlayer::dump(const Engine *engine, FILE *f)
	{
		const Recorder *rec = &engine->m_rec;
		unsigned int n = rec->count();
		RecordPlayer d(engine, true);

		fprintf(f, "ADB flight recorder: %u entries%s\n", n,
			rec->lost() ? ", some lost (it was full)" : "");
		for (unsigned int i = 0; i < n; i++)
			d.entry(rec->entry(i), f);
		d.end(f);
	}

	Log::Log(Engine *engine)
		: m_engine(engine), m_decoder(engine, false), m_lost(0)
	{
	}

	/* The recorder's new entries, decoded and printed; dropped if they wouldn't show */
	void Log::poll()
	{
		Recorder *rec = m_engine->recorder();
		uint32_t e;

		if (!Tdl::Log::shows(LogSub_Adb, Tdl::Log::Level_Debug)) {
			rec->clear();
			m_decoder.reset();
			m_lost = rec->lost();
			return;
		}
		for (unsigned int i = 0; i < PER_POLL && rec->read(&e); i++)
			m_decoder.entry(e, nullptr);
		uint32_t lost = rec->lost();
		if (lost != m_lost) {
			tlog_debug(LogSub_Adb, "the recorder was full: %lu entries lost",
				   (unsigned long)(lost - m_lost));
			m_lost = lost;
		}
	}
#else
	Log::Log(Engine *)
	{
	}

	void Log::poll()
	{
	}
#endif /* ADB_RECORDER */

};
