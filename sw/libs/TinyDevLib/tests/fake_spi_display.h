/*
 * A simulated SSD1351 panel on a fake SPI bus, plus a fake GPIO pin for
 * its D/C line, for host tests.
 *
 * It models the D/C line (low = command byte, high = arguments and
 * data), the column and row window commands and the RAM write with its
 * address pointer. Every other command is accepted and ignored, which
 * also makes it usable as a sink for the other SPI display drivers.
 *
 * The tests must be built without TDL_INLINE_GPIO: the fake pin relies
 * on the generic GPIOPin wrapper.
 */
#ifndef _TDL_TESTS_FAKE_SPI_DISPLAY_H
#define _TDL_TESTS_FAKE_SPI_DISPLAY_H

#include <cstring>
#include <cstddef>

#include "tdl_spi.h"
#include "tdl_gpio.h"

/* A pin whose level lives in a bool somewhere. Invalid if that's NULL */
class __FakePin {
public:
	__FakePin(bool *level) : m_level(level) { }

	void set_dir(Tdl::gpio_dir_t, bool = false) const { }
	void set_pull(Tdl::gpio_pull_t) const { }
	void set(bool value) const { if (m_level) *m_level = value; }
	bool get() const { return m_level && *m_level; }
	bool is_valid() const { return m_level != nullptr; }
private:
	bool *m_level;
};
typedef Tdl::GPIOPinImpl<__FakePin> FakePin;

struct FakeSSD1351 : public Tdl::SPIDev {
	static const int SIZE = 128;

	/* Level of the D/C line, driven by the driver through a FakePin */
	bool		dc = true;

	/* Display RAM, [row][column], in the pixel's CPU value (the bytes
	 * on the wire are big endian). Starts filled with 0xa5a5.
	 */
	uint16_t	ram[SIZE][SIZE];

	/* RAM pointer and its window */
	int		c0 = 0, c1 = SIZE - 1, r0 = 0, r1 = SIZE - 1;
	int		col = 0, row = 0;

	/* What the tests look at */
	int		bad = 0;	/* invalid windows, data with no RAM write command */
	unsigned long	pixels = 0;	/* pixels written since creation */
	int		selected = 0;

	FakeSSD1351() { memset(ram, 0xa5, sizeof(ram)); }

	int configure(unsigned int, bit_order_t, mode_t) { return 0; }
	int read(uint8_t *, size_t, uint8_t) { return Tdl::ERR_IO; }
	int transfer(const uint8_t *, uint8_t *, size_t) { return Tdl::ERR_IO; }
	int select() { selected++; return 0; }
	void deselect() { if (selected) selected--; }

	int cmd(const uint8_t *c, size_t cl, const uint8_t *d, size_t dl)
	{
		write(c, cl);
		write(d, dl);
		return cl + dl;
	}

	int write(const uint8_t *d, size_t len)
	{
		for (size_t i = 0; i < len; i++) {
			if (!dc)
				command(d[i]);
			else
				data(d[i]);
		}
		return len;
	}

private:
	int	m_cmd = -1, m_nargs = 0;
	uint8_t	m_args[2];
	bool	m_have_hi = false;
	uint8_t	m_hi = 0;

	void command(uint8_t c)
	{
		m_cmd = c;
		m_nargs = 0;
		if (c == 0x5c) {	/* Write RAM: back to the window's origin */
			col = c0;
			row = r0;
			m_have_hi = false;
		}
	}

	void data(uint8_t b)
	{
		switch (m_cmd) {
		case 0x15:	/* Set column window */
		case 0x75:	/* Set row window */
			if (m_nargs < 2)
				m_args[m_nargs++] = b;
			if (m_nargs != 2)
				break;
			m_nargs = 3;
			if (m_args[0] > m_args[1] || m_args[1] >= SIZE) {
				bad++;
				break;
			}
			if (m_cmd == 0x15) {
				c0 = m_args[0];
				c1 = m_args[1];
			} else {
				r0 = m_args[0];
				r1 = m_args[1];
			}
			break;
		case 0x5c:	/* Write RAM */
			if (!m_have_hi) {
				m_hi = b;
				m_have_hi = true;
				break;
			}
			m_have_hi = false;
			ram[row][col] = (m_hi << 8) | b;
			pixels++;
			if (++col > c1) {
				col = c0;
				if (++row > r1)
					row = r0;
			}
			break;
		default:	/* Arguments of commands we don't model */
			break;
		}
	}
};

#endif /* _TDL_TESTS_FAKE_SPI_DISPLAY_H */
