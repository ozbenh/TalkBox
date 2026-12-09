#ifndef _TDL_SPI_H
#define _TDL_SPI_H

#include "tdl_common.h"

namespace Tdl {

	/* Abstract base class */
	class SPIDev {
	public:
		typedef enum {
			msb_first,
			lsb_first,
		} bit_order_t;

		typedef enum {
			mode_0,
			mode_1,
			mode_2,
			mode_3,
		} mode_t;

		// XXX TODO: Add support for non-8-bit transfers ?

		/*
		 * This needs to be called to verify the config is supported
		 */
		virtual int configure(unsigned int freq = 10000000,
				      bit_order_t bit_order = msb_first,
				      mode_t mode = mode_0) = 0;

		/*
		 * High level (auto-CS)
		 *
		 * Note: These can *also* be called within a select()/deselect()
		 * block. In that case, those methods will leave CS alone, allowing
		 * to perform "bulk" commands.
		 */

		/* Simple write . Returns number of bytes processed or SPI_ERROR~ */
		virtual int write(const uint8_t *data, size_t len) = 0;

		/* Simple read. Returns number of bytes processed or SPI_ERROR */
		virtual int read(uint8_t *out_data, size_t len, uint8_t send_val = 0xff) = 0;

		/* Command write (just two consecutive writes). Returns total number
		 * of bytes processed (basically a single write of command + data)
		 * or SPI_ERROR. This isn't strictly necessary but a convenient shortcut
		 * especially if the hardware doesn't support raw_transfer()
		 */
		virtual int cmd(const uint8_t *cmd, size_t cmd_len,
				const uint8_t *data, size_t data_len) = 0;

		/* Transfer. In/out buffers are optional, if out buffer isn't specified
		 * then undefined values will be written
		 */
		virtual int transfer(const uint8_t *out_data, uint8_t *in_data, size_t len) = 0;

		/*
		 * Low level (manual-CS)
		 *
		 * These might return ERR_UNSUPPORTED on some implementations
		 */

		/* CS control. select() will fail if manual control is unsupported */
		virtual int select() = 0;
		virtual void deselect() = 0;
	};

};

#endif /* _TDL_SPI_H */
