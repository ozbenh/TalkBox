#ifndef _TDL_SPI_RP2040_H
#define _TDL_SPI_RP2040_H

#include <hardware/spi.h>

#include "tdl_spi.h"

namespace Tdl {


	class SPIDevRP2040 : public SPIDev {
	public:
		/* Note: SPI engine init and pin config is expected to be done
		 *       by the caller. Chip select is always manually controlled
		 */
		SPIDevRP2040(int cs_pin, spi_inst_t * port = spi0);
		~SPIDevRP2040();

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
		int setup(bool force = false);
		int __select();
		void __deselect();
	
		spi_inst_t *		m_port;
		unsigned int		m_port_no;
		int			m_cs;
		unsigned int		m_selected;

		typedef struct hw_config {
			mode_t		mode;
			unsigned int	freq;
		} hw_config_t;

		hw_config_t		m_config;
		static const unsigned int MAX_HW_CONFIGS = 2;
		static hw_config_t	s_hw_configs[MAX_HW_CONFIGS];
	};

};

#endif /* _TDL_SPI_RP2040_H */
