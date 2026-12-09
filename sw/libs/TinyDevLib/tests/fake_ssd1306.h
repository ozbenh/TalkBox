/*
 * A simulated SSD1306 panel on a fake I2C bus, for host tests.
 *
 * It models what the drivers rely on: the control byte, the command
 * decoder (with the argument count of each command, arguments may come
 * in a later transfer) and the display RAM with its address pointer, in
 * both horizontal and page addressing modes. It does not model timing,
 * the charge pump or anything analog.
 *
 * Constructed with sh1106 = true it behaves like an SH1106 instead: 132
 * columns of RAM, page addressing only, and the SSD1306-only commands
 * 0x20 (memory mode) and 0x8d (charge pump) take no argument, so that
 * the byte following them is decoded as a command, as the real chip does.
 *
 * Reads: an SH1106 returns display RAM from the pointer (after a dummy
 * byte, unless sh1106_dummy is cleared) if the last control byte
 * written was the data one, else its status byte. An SSD1306 doesn't
 * acknowledge reads, unless status_reads is set: then it answers every
 * read with its status byte.
 */
#ifndef _TDL_TESTS_FAKE_SSD1306_H
#define _TDL_TESTS_FAKE_SSD1306_H

#include <cstdio>
#include <cstring>
#include <cstddef>

#include "tdl_i2c.h"

struct FakeSSD1306 : public Tdl::I2CDev {
	/* Display RAM: 8 pages of 128 columns (132 for an SH1106), one byte
	 * per 8 pixel column, LSB at the top. Starts filled with 0xa5 so
	 * that untouched bytes can be told from cleared ones.
	 */
	uint8_t	ram[8][132];
	bool	sh1106;
	int	ncols;

	/* RAM pointer and its window */
	int	col = 0, page = 0;
	int	c0 = 0, c1, p0 = 0, p1 = 7;

	/* Registers the tests look at */
	int	mode = 2;		/* 0 horizontal, 2 page (reset default) */
	int	mux = 63, compins = 0x12, pump = 0, contrast = 0x7f;
	bool	on = false, inv = false;

	/* Bus statistics */
	int	xfers = 0, maxlen = 0;
	int	data_bytes = 0;		/* the bytes the driver wrote to RAM */
	int	unknown = 0;		/* unknown commands or control bytes */

	/* Set to make the device stop answering (NAK) */
	bool	nak = false;

	/* Reads, see the top of the file */
	bool	sh1106_dummy = true;
	bool	status_reads = false;

	FakeSSD1306(bool sh1106 = false)
		: I2CDev(0x3c), sh1106(sh1106), ncols(sh1106 ? 132 : 128)
	{
		c1 = ncols - 1;
		memset(ram, 0xa5, sizeof(ram));
	}

	/* Pixel as the panel would show it (RAM coordinates) */
	bool pixel(int x, int y) const { return (ram[y >> 3][x] >> (y & 7)) & 1; }

	/* True while a command is still waiting for arguments */
	bool pending() const { return m_need != 0; }

	int configure() { return 0; }
	int write_write(const uint8_t *, size_t, const uint8_t *, size_t) { return Tdl::ERR_IO; }

	int read(uint8_t *out, size_t len)
	{
		if (nak || (!sh1106 && !status_reads))
			return Tdl::ERR_IO;
		uint8_t status = on ? 0x00 : 0x40;
		for (size_t i = 0; i < len; i++) {
			if (!sh1106 || !m_data) {
				out[i] = status;
			} else if (i == 0 && sh1106_dummy) {
				out[i] = 0xff;
			} else {
				out[i] = ram[page][col];
				if (++col >= ncols)
					col = 0;
			}
		}
		return len;
	}

	int write_read(const uint8_t *c, size_t cl, uint8_t *out, size_t len)
	{
		int n = write(c, cl);
		if (n < 0)
			return n;
		int m = read(out, len);
		return m < 0 ? m : n + m;
	}

	int cmd(const uint8_t *c, size_t cl, const uint8_t *d, size_t dl)
	{
		uint8_t b[cl + dl];
		memcpy(b, c, cl);
		memcpy(b + cl, d, dl);
		return write(b, cl + dl);
	}

	int write(const uint8_t *d, size_t len)
	{
		if (nak)
			return Tdl::ERR_IO;
		xfers++;
		if ((int)len > maxlen)
			maxlen = len;
		if (len == 0)
			return 0;
		if (d[0] == 0x00 || d[0] == 0x40)
			m_data = d[0] == 0x40;

		/* The first byte says what the rest of the transfer is. The
		 * drivers only use "all commands" and "all data".
		 */
		for (size_t i = 1; i < len; i++) {
			if (d[0] == 0x00)
				command_byte(d[i]);
			else if (d[0] == 0x40)
				data_byte(d[i]);
			else
				unknown++;
		}
		return len;
	}

private:
	int	m_pending = 0, m_need = 0, m_got = 0;
	/* The last control byte written was the data one */
	bool	m_data = false;
	uint8_t	m_args[2];

	/* Data goes to the RAM at the pointer, which then advances */
	void data_byte(uint8_t b)
	{
		data_bytes++;
		ram[page][col] = b;
		if (mode == 0) {
			if (++col > c1) {
				col = c0;
				if (++page > p1)
					page = p0;
			}
		} else if (++col >= ncols)
			col = 0;	/* page mode: stays in the page */
	}

	int nargs(uint8_t c) const
	{
		switch (c) {
		case 0x20: case 0x8d:
			return sh1106 ? 0 : 1;
		case 0x21: case 0x22:
			return sh1106 ? 0 : 2;
		case 0x81: case 0xa8: case 0xd3: case 0xd5: case 0xd9:
		case 0xda: case 0xdb:
			return 1;
		default:
			return 0;
		}
	}

	void command_byte(uint8_t c)
	{
		if (m_need) {
			m_args[m_got++] = c;
			if (m_got == m_need) {
				m_need = 0;
				execute(m_pending, m_args[0], m_args[1]);
			}
			return;
		}
		m_need = nargs(c);
		if (m_need) {
			m_pending = c;
			m_got = 0;
			m_args[0] = m_args[1] = 0;
		} else
			execute(c, 0, 0);
	}

	void execute(uint8_t c, uint8_t a, uint8_t b)
	{
		if (sh1106 && (c == 0x20 || c == 0x8d))
			;	/* not SH1106 commands, see the top of the file */
		else if (c <= 0x0f) col = (col & 0xf0) | c;
		else if (c <= 0x1f) col = (col & 0x0f) | ((c & 0x0f) << 4);
		else if ((c & 0xf8) == 0xb0) page = c & 7;
		else if (c == 0x20) mode = a;
		else if (c == 0x21) { c0 = a; c1 = b; col = c0; }
		else if (c == 0x22) { p0 = a; p1 = b; page = p0; }
		else if (c == 0x81) contrast = a;
		else if (c == 0x8d) pump = a;
		else if (c == 0xa8) mux = a;
		else if (c == 0xda) compins = a;
		else if (c == 0xae) on = false;
		else if (c == 0xaf) on = true;
		else if (c == 0xa6) inv = false;
		else if (c == 0xa7) inv = true;
		else if (c == 0xd3 || c == 0xd5 || c == 0xd9 || c == 0xdb ||
			 c == 0x2e || c == 0xa4 || c == 0xa5 ||
			 c == 0xa0 || c == 0xa1 || c == 0xc0 || c == 0xc8 || c == 0xe3 ||
			 (c >= 0x40 && c <= 0x7f))
			;	/* known, no state the tests need */
		else {
			unknown++;
			printf("FakeSSD1306: unknown command %02x\n", c);
		}
	}
};

#endif /* _TDL_TESTS_FAKE_SSD1306_H */
