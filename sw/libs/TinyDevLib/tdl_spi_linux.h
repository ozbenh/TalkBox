#ifndef _TDL_SPI_LINUX_H
#define _TDL_SPI_LINUX_H

#include "tdl_spi.h"

namespace Tdl {


	class SPIDevLinux : public SPIDev {
	public:
		/* Note: SPI engine init. This attached to an spidev and lets
		 * the kernel control the chip select. Configuration is done
		 * once by configure(), there should be only one user for a]
		 * given spidev instance.
		 *
		 * Note regarding CS "holding". The driver keeps track of
		 * how many times select were called. It does NOT immediately
		 * assert CS when select() is called for the first time however,
		 * what it does is if the count is elevated, transfers are done
		 * with a request to keep CS low.
		 *
		 * TODO: Support for multi-lines, configurable delays ... and more
		 */
		SPIDevLinux(const char *port_path);
		~SPIDevLinux();

		virtual int configure(unsigned int freq = 10000000,
				      bit_order_t bit_order = msb_first,
				      mode_t mode = mode_0);

		virtual int write(const uint8_t *data, size_t len);
		virtual int read(uint8_t *out_data, size_t len, uint8_t send_val = 0xff);
		virtual int cmd(const uint8_t *cmd, size_t cmd_len,
				const uint8_t *data, size_t data_len);
		virtual int select();
		virtual void deselect();
		virtual int transfer(const uint8_t *out_data, uint8_t *in_data, size_t len);

	private:
		int 			m_port;
		const char *		m_port_path;
		unsigned int		m_selected;
		unsigned int		m_freq;
		unsigned int		m_bits;
	};

};

#endif /* _TDL_SPI_LINUX_H */
