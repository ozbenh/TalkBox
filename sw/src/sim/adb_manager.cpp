/*
 * Mac OS's ADB Manager, Apple's documented procedure (adb_manager.h)
 */
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "adb_manager.h"

/* After the bus reset, before the first command: devices re-initialise */
#define SETTLE			Sim::ms(5)
/* Attempts at moving devices off one address before giving up */
#define MAX_MOVES		16
/* The SE ROM's passes ($162) */
#define SE_PASS_COUNT		50

AdbManager::AdbManager(Sim::Scheduler *sim, AdbController *ctl, Listener *listener, Procedure procedure)
	: m_ctl(ctl), m_listener(listener), m_procedure(procedure), m_timer(sim, this),
	  m_phase(IDLE), m_restart(false), m_table_count(0), m_pending_count(0)
{
	memset(m_dev, 0, sizeof(m_dev));
	memset(m_in_use, 0, sizeof(m_in_use));
	memset(&m_stats, 0, sizeof(m_stats));
	m_ctl->set_client(this);
}

void AdbManager::log(const char *fmt, ...)
{
	char line[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	m_listener->log(this, Listener::DOES, line);
}

void AdbManager::log(Listener::Kind kind, const char *fmt, ...)
{
	char line[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	m_listener->log(this, kind, line);
}

/* A command to the controller, logged as it goes */
void AdbManager::command(uint8_t cmd, const uint8_t *data, unsigned int len)
{
	unsigned int addr = cmd >> 4, code = cmd & 0xf;
	char bytes[3 * 8 + 1] = "";

	for (unsigned int i = 0; i < len && i < 8; i++)
		snprintf(bytes + 3 * i, 4, " %02x", data[i]);
	if (code == 0)
		log(Listener::SENDS, "SendReset to %u", addr);
	else if (code == 1)
		log(Listener::SENDS, "Flush to %u", addr);
	else if (AdbHost::is_listen(cmd))
		log(Listener::SENDS, "Listen R%u to %u:%s", code & 3, addr, bytes);
	else if (AdbHost::is_talk(cmd))
		log(Listener::SENDS, "Talk R%u to %u", code & 3, addr);
	else
		log(Listener::SENDS, "command %02x", cmd);
	m_ctl->command(cmd, data, len);
}

void AdbManager::start()
{
	log(Listener::SENDS, "bus reset, then address resolution (%s)",
	    m_procedure == SE_ROM ? "the SE ROM's" : "Apple's documented procedure");
	m_timer.cancel();
	memset(m_dev, 0, sizeof(m_dev));
	memset(m_in_use, 0, sizeof(m_in_use));
	m_table_count = 0;
	m_ctl->set_autopoll(false);
	m_phase = RESETTING;
	/* Otherwise once the command under way is over */
	m_restart = m_ctl->busy();
	if (!m_restart)
		m_ctl->reset();
}

void AdbManager::listen(unsigned int addr, unsigned int reg, const uint8_t *data, unsigned int len)
{
	TDL_ASSERT(m_pending_count < 4 && len <= 8);
	Pending *p = &m_pending[m_pending_count++];
	p->cmd = AdbHost::listen_cmd(addr, reg);
	memcpy(p->data, data, len);
	p->len = len;
	if (m_phase == POLLING && !m_ctl->busy())
		send_pending();
}

void AdbManager::send_pending()
{
	if (!m_pending_count)
		return;
	Pending p = m_pending[0];
	m_pending_count--;
	memmove(m_pending, m_pending + 1, m_pending_count * sizeof(Pending));
	command(p.cmd, p.data, p.len);
}

void AdbManager::expired(Sim::Timer *timer)
{
	if (m_phase != RESETTING)
		return;
	m_phase = PROBING;
	/* The SE ROM probes address 0 too */
	m_probe = m_procedure == SE_ROM ? 0 : 1;
	next_probe();
}

void AdbManager::next_probe()
{
	if (m_probe <= 15) {
		command(AdbHost::talk_cmd(m_probe, 3), nullptr, 0);
		return;
	}
	if (m_procedure == SE_ROM) {
		m_work = 0;
		for (unsigned int a = 0; a < 16; a++)
			if (m_in_use[a])
				m_work |= 1u << a;
		if (!m_work) {
			finish();
			return;
		}
		m_phase = SE_PASSES;
		m_pass = 0;
		m_probe = 0;
		se_next();
		return;
	}
	m_probe = 1;
	next_resolve();
}

/* An entry at the table's end. The ROM would also make one for a device
 * found at address 0, and then take it for the table's end; left out
 */
void AdbManager::table_add(unsigned int addr)
{
	if (addr != 0 && m_table_count < 16)
		m_table[m_table_count++] = (uint8_t)addr;
}

/* Resolution is over: the controller polls */
void AdbManager::finish()
{
	if (m_procedure == SE_ROM) {
		/* The SE ROM always has a keyboard at 2 and a mouse at 3 */
		for (unsigned int a = 2; a <= 3; a++) {
			if (!m_dev[a].present) {
				m_dev[a] = { true, a, 1 };
				table_add(a);
			}
		}
	} else {
		m_table_count = 0;
		for (unsigned int a = 1; a < 16; a++)
			if (m_dev[a].present)
				table_add(a);
	}
	char table[16 * 24] = "";
	size_t at = 0;
	for (unsigned int i = 0; i < m_table_count && at < sizeof(table); i++) {
		const Device *d = &m_dev[m_table[i]];
		at += snprintf(table + at, sizeof(table) - at, " %u (found at %u, handler %u)",
			       m_table[i], d->orig, d->handler);
	}
	log("devices:%s; autopoll on", m_table_count ? table : " none");

	m_stats.resolutions++;
	m_phase = POLLING;
	m_ctl->set_devices(m_table, m_table_count);
	m_ctl->set_autopoll(true);
	send_pending();
}

/* The SE ROM: the next address in use at or after m_probe, this pass or
 * the next
 */
void AdbManager::se_next()
{
	for (;;) {
		while (m_probe <= 15 && !((m_work >> m_probe) & 1))
			m_probe++;
		if (m_probe <= 15)
			break;
		if (++m_pass == SE_PASS_COUNT) {
			finish();
			return;
		}
		m_probe = 0;
	}
	se_move();
}

void AdbManager::se_move()
{
	/* The highest address not in use */
	m_to = -1;
	for (int a = 15; a >= 0; a--) {
		if (!((m_work >> a) & 1)) {
			m_to = a;
			break;
		}
	}
	if (m_to < 0) {
		finish();
		return;
	}
	uint8_t r3[2] = { (uint8_t)m_to, 0xfe };
	m_se_step = SE_MOVE;
	command(AdbHost::listen_cmd(m_probe, 3), r3, 2);
}

/* The next address in use, from m_probe */
void AdbManager::next_resolve()
{
	while (m_probe <= 15 && !m_in_use[m_probe])
		m_probe++;
	if (m_probe > 15) {
		finish();
		return;
	}
	m_phase = MOVING;
	m_last = -1;
	m_moves = 0;
	move_one();
}

int AdbManager::free_address() const
{
	for (int a = 15; a >= 1; a--)
		if (!m_in_use[a] && !m_dev[a].present)
			return a;
	return -1;
}

void AdbManager::move_one()
{
	m_to = free_address();
	if (m_to < 0 || ++m_moves > MAX_MOVES) {
		m_stats.errors++;
		m_stats.last_error = "address resolution: can't move a device";
		log("error: %s from %u", m_stats.last_error, m_probe);
		m_probe++;
		next_resolve();
		return;
	}
	uint8_t r3[2] = { (uint8_t)m_to, 0xfe };
	log("Listen R3 to %u: move one to %u", m_probe, m_to);
	m_move = MV_LISTEN;
	command(AdbHost::listen_cmd(m_probe, 3), r3, 2);
}

void AdbManager::report(unsigned int addr, const uint8_t *data, unsigned int len)
{
	m_listener->data(this, addr, data, len);
}

void AdbManager::command_done(uint8_t cmd, const AdbHost::Result *r)
{
	if (r->status == AdbHost::Result::ERROR) {
		m_stats.errors++;
		m_stats.last_error = r->error;
		log("error, command %02x: %s", cmd, r->error);
	}
	bool reply = r->status == AdbHost::Result::OK && r->len >= 2;

	/* What a Talk got */
	if (AdbHost::is_talk(cmd)) {
		char bytes[3 * 8 + 1] = "";
		for (unsigned int i = 0; i < r->len && i < 8; i++)
			snprintf(bytes + 3 * i, 4, " %02x", r->data[i]);
		if (reply)
			log(Listener::GETS, "Talk R%u to %u response:%s%s", cmd & 3, cmd >> 4, bytes,
			    r->srq ? " (SRQ)" : "");
		else
			log(Listener::GETS, "Talk R%u to %u: no response%s", cmd & 3, cmd >> 4,
			    r->srq ? " (SRQ)" : "");
	}

	if (m_restart) {
		m_restart = false;
		m_ctl->reset();
		return;
	}

	switch (m_phase) {
	case IDLE:
		return;

	case RESETTING:
		if (m_procedure == SE_ROM)
			expired(&m_timer);
		else
			m_timer.start_in(SETTLE);
		return;

	case PROBING:
		if (reply) {
			m_in_use[m_probe] = true;
			if (m_procedure == SE_ROM) {
				m_dev[m_probe] = { true, m_probe, r->data[1] };
				table_add(m_probe);
			}
		}
		m_probe++;
		next_probe();
		return;

	case SE_PASSES: {
		uint8_t r3[2];
		switch (m_se_step) {
		case SE_MOVE:
			m_se_step = SE_ASK;
			command(AdbHost::talk_cmd(m_probe, 3), nullptr, 0);
			return;
		case SE_ASK:
			if (reply) {
				log("pass %u: %u answers still, the one moved to %u stays",
				    m_pass, m_probe, m_to);
				/* Several were there: the moved one stays */
				m_work |= 1u << m_to;
				m_dev[m_to] = m_dev[m_probe];
				m_dev[m_probe].handler = r->data[1];
				table_add(m_to);
				m_probe++;
				se_next();
				return;
			}
			r3[0] = (uint8_t)m_probe;
			r3[1] = 0xfe;
			m_se_step = SE_BACK;
			command(AdbHost::listen_cmd(m_to, 3), r3, 2);
			return;
		case SE_BACK:
			m_se_step = SE_CHECK;
			command(AdbHost::talk_cmd(m_to, 3), nullptr, 0);
			return;
		case SE_CHECK:
			if (reply) {
				log("pass %u: the one moved from %u to %u didn't come back: stays",
				    m_pass, m_probe, m_to);
				/* It didn't come back: it is there */
				m_work |= 1u << m_to;
				m_dev[m_to] = m_dev[m_probe];
				m_dev[m_to].handler = r->data[1];
				table_add(m_to);
			}
			m_probe++;
			se_next();
			return;
		}
		return;
	}

	case MOVING:
		switch (m_move) {
		case MV_LISTEN:
			m_move = MV_CHECK;
			command(AdbHost::talk_cmd(m_to, 3), nullptr, 0);
			return;
		case MV_CHECK:
			log("moved from %u to %u: %s", m_probe, m_to,
			    reply ? "answers there" : "nobody answers there");
			if (reply) {
				m_dev[m_to] = { true, m_probe, r->data[1] };
				m_last = m_to;
			}
			m_move = MV_AGAIN;
			command(AdbHost::talk_cmd(m_probe, 3), nullptr, 0);
			return;
		case MV_AGAIN:
			log("Talk R3 to %u again: %s", m_probe,
			    reply ? "another answers" : "nobody left");
			if (reply) {
				move_one();
				return;
			}
			if (m_last < 0) {
				m_probe++;
				next_resolve();
				return;
			}
			{
				uint8_t r3[2] = { (uint8_t)m_probe, 0xfe };
				m_move = MV_BACK;
				command(AdbHost::listen_cmd(m_last, 3), r3, 2);
			}
			return;
		case MV_BACK:
			log("moved the last one, at %u, back to %u", m_last, m_probe);
			m_dev[m_probe] = m_dev[m_last];
			m_dev[m_last].present = false;
			m_probe++;
			next_resolve();
			return;
		}
		return;

	case POLLING:
		send_pending();
		return;
	}
}
