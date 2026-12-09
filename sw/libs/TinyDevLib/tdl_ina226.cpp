/*
 * Driver for TI's INA226 (tdl_ina226.h)
 */
#include "tdl_ina226.h"

/* The registers we use */
#define INA226_CONFIG		0x00
#define INA226_SHUNT		0x01
#define INA226_BUS		0x02
#define INA226_MANUFACTURER	0xfe

/* What the manufacturer ID register holds: "TI" */
#define INA226_TI		0x5449

/* The configuration: bit 14 always reads 1, then 64 averages (AVG = 011), 1.1 ms for the
 * bus and the shunt conversions (VBUSCT = VSHCT = 100), and both measured continuously
 * (MODE = 111)
 */
#define INA226_CONFIG_RUN	(0x4000 | 3 << 9 | 4 << 6 | 4 << 3 | 7)

/* The size of one step of the shunt voltage, in nV, and of the bus voltage, in uV */
#define INA226_SHUNT_STEP_NV	2500
#define INA226_BUS_STEP_UV	1250

Tdl::INA226::INA226(I2CDev *dev) : m_dev(dev)
{
}

int Tdl::INA226::read_reg(uint8_t reg, uint16_t *val)
{
	uint8_t data[2];

	if (m_dev->write_read(&reg, 1, data, sizeof(data)) < 0)
		return ERR_IO;
	/* The chip sends the high byte first */
	*val = data[0] << 8 | data[1];
	return ERR_OK;
}

int Tdl::INA226::write_reg(uint8_t reg, uint16_t val)
{
	const uint8_t data[] = { reg, (uint8_t)(val >> 8), (uint8_t)val };

	if (m_dev->write(data, sizeof(data)) < 0)
		return ERR_IO;
	return ERR_OK;
}

int Tdl::INA226::setup()
{
	uint16_t id;

	if (read_reg(INA226_MANUFACTURER, &id) != ERR_OK || id != INA226_TI)
		return ERR_NOT_FOUND;
	return write_reg(INA226_CONFIG, INA226_CONFIG_RUN);
}

int Tdl::INA226::read_shunt_uv(int32_t *uv)
{
	uint16_t val;
	int err = read_reg(INA226_SHUNT, &val);

	if (err != ERR_OK)
		return err;
	/* The register holds a signed value, in two's complement */
	*uv = (int32_t)(int16_t)val * INA226_SHUNT_STEP_NV / 1000;
	return ERR_OK;
}

int Tdl::INA226::read_bus_mv(uint32_t *mv)
{
	uint16_t val;
	int err = read_reg(INA226_BUS, &val);

	if (err != ERR_OK)
		return err;
	*mv = (uint32_t)val * INA226_BUS_STEP_UV / 1000;
	return ERR_OK;
}
