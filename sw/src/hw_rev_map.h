#ifndef __HW_REV_MAP_H
#define __HW_REV_MAP_H

/*
 * The board revisions and what differs between them. The code names each
 * GPIO by what it does on TalkBox, a TB_GPIO_* value, and HwRev::gpio()
 * gives its number on the board that runs it. pico_init() calls
 * HwRev::detect() first thing at boot, before it touches any pin.
 *
 * Any other difference between the boards gets its helper here too.
 */

#include <cstdint>

/* Each TalkBox GPIO, with the name of its net in the schematic */
enum TbGpio {
	/* LocalTalk: the data, then pair A's and pair B's enables, three
	 * GPIOs in a row (net/localtalk/tx.pio); and the two receivers
	 */
	TB_GPIO_LT_TXD,
	TB_GPIO_LT_TXEN_A,
	TB_GPIO_LT_TXEN_B,
	TB_GPIO_LT_RXA,
	TB_GPIO_LT_RXB,

	/* ADB: the data line, the power key's drive and read, and the +5 V
	 * through R35/R36 (an ADC input)
	 */
	TB_GPIO_ADB_RX,
	TB_GPIO_ADB_TX,
	TB_GPIO_PSW_RX,
	TB_GPIO_PSW_TX,
	TB_GPIO_ADB_5V_SENSE,

	/* The USB host sockets: J9 (D- right after D+), J14 (D- right
	 * before D+), and U4, their power switch: its enable and its fault
	 * output
	 */
	TB_GPIO_USB_DP,
	TB_GPIO_USB_DM,
	TB_GPIO_USB2_DP,
	TB_GPIO_USB2_DM,
	TB_GPIO_HOST_PWR,
	TB_GPIO_HOST_FLT,

	/* The display's I2C bus (I2C0), which U6 shares */
	TB_GPIO_I2C_SDA,
	TB_GPIO_I2C_SCL,

	/* The display module's keys on J8, to ground: BTN1 to BTN4, which
	 * are K4 ("*"), K3 ("#"), K2 ("<", down) and K1 (">", up)
	 */
	TB_GPIO_BTN_BACK,
	TB_GPIO_BTN_OK,
	TB_GPIO_BTN_NEXT,
	TB_GPIO_BTN_PREV,

	/* The case LEDs on J4 */
	TB_GPIO_LED1,
	TB_GPIO_LED2,

	/* The debug UART on J5 */
	TB_GPIO_DBG_TX,
	TB_GPIO_DBG_RX,

	TB_GPIO_COUNT
};

namespace HwRev {
	enum Rev {
		Rev_0_7,
		Rev_0_8,

		Rev_Count
	};

	/* Find out which board this is. Call it once at boot, before any
	 * other code sets up a GPIO.
	 */
	void		detect(void);

	/* Return the board's revision, as detect() found it */
	Rev		rev(void);

	/* Return the board's revision as text, "0.7" or "0.8" */
	const char	*name(void);

	/* Return the GPIO number of g on this board */
	unsigned int	gpio(TbGpio g);

	/* Return the number of the UART on TB_GPIO_DBG_TX and TB_GPIO_DBG_RX,
	 * 0 or 1
	 */
	unsigned int	dbg_uart(void);
};

#endif /* __HW_REV_MAP_H */
