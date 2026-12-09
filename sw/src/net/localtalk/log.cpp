/*
 * LocalTalk in the log (log.h)
 */
#include "tdl_timer.h"

#include "log_subsystems.h"

#include "llap.h"
#include "log.h"

using namespace Tdl;

namespace Lt {

	static const char *llap_type(uint8_t type)
	{
		switch (type) {
		case Llap_Enq: return "ENQ";
		case Llap_Ack: return "ACK";
		case Llap_Rts: return "RTS";
		case Llap_Cts: return "CTS";
		}
		return type & LLAP_CONTROL ? "control?" : "data";
	}

	static const char *what(uint8_t w)
	{
		switch (w) {
		case What_Detect: return ", counted";
		case What_Bad: return ", dropped";
		case What_Cts: return ", CTS sent";
		case What_Ack: return ", ACK sent";
		case What_Data: return ", our data sent";
		case What_Received: return ", received";
		case What_NoSkb: return ", no buffer";
		case What_Busy: return ", sender busy";
		}
		return "";
	}

	void format(const BurstLog *b, char *buf, unsigned int size)
	{
		char frame[48] = "";

		if (b->len >= 5)
			snprintf(frame, sizeof(frame), ", %s %u -> %u, %u bytes",
				 llap_type(b->hdr[HDR_TYPE]), b->hdr[HDR_SRC], b->hdr[HDR_DST],
				 b->len - 2);
		else if (b->len)
			snprintf(frame, sizeof(frame), ", %u bytes", b->len);
		snprintf(buf, size, "%c: %lu us%s%s%s%s", 'A' + b->pair, (unsigned long)b->length,
			 frame, b->len && !b->good ? ", FCS bad" : "",
			 b->aborted ? ", aborted" : "", what(b->what));
	}

	void print(const BurstLog *b, FILE *f)
	{
		char text[128];

		format(b, text, sizeof(text));
		fprintf(f, "[lt] %10.3f ms  %s\n", b->start / 1e3, text);
	}

	Log::Log(Engine *engine)
		: m_engine(engine), m_lost(0), m_state(Engine::State_Idle), m_pair(-1), m_node(0),
		  m_edges(0), m_edges_since(0)
	{
	}

	void Log::poll()
	{
		int state = m_engine->state(), pair = m_engine->pair(), node = m_engine->node();

		if (state != m_state || pair != m_pair) {
			if (state == Engine::State_Active)
				tlog_info(LogSub_Lt, "the Mac sends on pair %c", 'A' + pair);
			else
				tlog_info(LogSub_Lt, "looking for the Mac's pair");
			m_state = state;
			m_pair = pair;
		}
		if (node != m_node) {
			if (node)
				tlog_info(LogSub_Lt, "our node ID is %d", node);
			m_node = node;
		}

		BurstLog b;

		for (unsigned int i = 0; i < PER_POLL && m_engine->read_log(&b); i++) {
			if (!b.len && !b.aborted && b.what == What_None) {
				if (!m_edges)
					m_edges_since = b.start;
				m_edges++;
				continue;
			}
			if (Tdl::Log::shows(LogSub_Lt, Tdl::Log::Level_Debug)) {
				char text[128];

				format(&b, text, sizeof(text));
				Tdl::Log::write_at(b.start, LogSub_Lt, Tdl::Log::Level_Debug, "%s",
						   text);
			}
		}

		uint32_t lost = m_engine->stats()->log_lost;

		if (lost != m_lost) {
			tlog_debug(LogSub_Lt, "the Engine's log was full: %lu bursts lost",
				   (unsigned long)(lost - m_lost));
			m_lost = lost;
		}
		if (m_edges && timer_now_us() - m_edges_since >= EDGES_US) {
			if (Tdl::Log::shows(LogSub_Lt, Tdl::Log::Level_Debug))
				Tdl::Log::write_at(m_edges_since, LogSub_Lt, Tdl::Log::Level_Debug,
						   "%u lone edges", m_edges);
			m_edges = 0;
		}
	}

} /* namespace Lt */
