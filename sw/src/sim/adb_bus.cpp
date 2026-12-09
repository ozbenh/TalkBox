/*
 * The ADB line in the simulator (adb_bus.h)
 */
#include <cinttypes>

#include "adb_bus.h"

/* The line's signal in the trace. The ports' follow it */
#define VCD_ID_LINE	'!'
#define VCD_ID_LAST	'~'

AdbBus::Port::Port(AdbBus *bus, const char *name)
	: m_bus(bus), m_name(name), m_low(false), m_vcd_id(0)
{
	/* The trace's signals are fixed when it starts */
	TDL_ASSERT(!bus->m_vcd);
	bus->m_ports.add_tail(this);
}

AdbBus::Port::~Port()
{
	unlink();
	pull(false);
}

void AdbBus::Port::pull(bool low)
{
	if (low == m_low)
		return;
	m_low = low;
	if (m_bus->m_vcd) {
		m_bus->vcd_time();
		m_bus->vcd_value(m_vcd_id, low);
	}
	if (low)
		m_bus->m_pulling++;
	else
		m_bus->m_pulling--;
	m_bus->update();
}

AdbBus::AdbBus(Sim::Scheduler *sim, Sim::time_ps_t rise_time)
	: m_sim(sim), m_rise_time(rise_time), m_rise(sim, this),
	  m_pulling(0), m_level(true), m_telling(false),
	  m_vcd(nullptr), m_vcd_last(0)
{
}

AdbBus::~AdbBus()
{
	/* The ports go first */
	TDL_ASSERT(m_ports.empty());
	if (m_vcd)
		fclose(m_vcd);
}

void AdbBus::update()
{
	if (m_pulling) {
		m_rise.cancel();
		if (m_level)
			set_level(false);
	} else if (!m_level) {
		if (!m_rise_time)
			set_level(true);
		else if (!m_rise.running())
			m_rise.start_in(m_rise_time);
	}
}

void AdbBus::expired(Sim::Timer *timer)
{
	if (!m_pulling && !m_level)
		set_level(true);
}

void AdbBus::set_level(bool level)
{
	m_level = level;
	if (m_vcd) {
		vcd_time();
		vcd_value(VCD_ID_LINE, level);
	}

	/* A port changed the line from edge(): the loop below tells */
	if (m_telling)
		return;
	m_telling = true;
	bool told;
	do {
		told = m_level;
		for (Port &p : m_ports)
			p.edge(m_sim->now(), told);
	} while (m_level != told);
	m_telling = false;
}

bool AdbBus::trace(const char *path)
{
	TDL_ASSERT(!m_vcd);

	FILE *f = fopen(path, "w");
	if (!f)
		return false;

	fprintf(f, "$timescale 1ps $end\n");
	fprintf(f, "$scope module adb $end\n");
	fprintf(f, "$var wire 1 %c line $end\n", VCD_ID_LINE);
	char id = VCD_ID_LINE;
	for (Port &p : m_ports) {
		/* Room for 93 ports */
		TDL_ASSERT(id < VCD_ID_LAST);
		p.m_vcd_id = ++id;
		fprintf(f, "$var wire 1 %c %s $end\n", p.m_vcd_id, p.m_name);
	}
	fprintf(f, "$upscope $end\n");
	fprintf(f, "$enddefinitions $end\n");

	fprintf(f, "#%" PRIu64 "\n", m_sim->now());
	fprintf(f, "$dumpvars\n");
	fprintf(f, "%d%c\n", m_level, VCD_ID_LINE);
	for (Port &p : m_ports)
		fprintf(f, "%d%c\n", p.m_low, p.m_vcd_id);
	fprintf(f, "$end\n");

	m_vcd = f;
	m_vcd_last = m_sim->now();
	return true;
}

void AdbBus::vcd_time()
{
	if (m_sim->now() == m_vcd_last)
		return;
	m_vcd_last = m_sim->now();
	fprintf(m_vcd, "#%" PRIu64 "\n", m_vcd_last);
}

void AdbBus::vcd_value(char id, bool value)
{
	fprintf(m_vcd, "%d%c\n", value, id);
}
