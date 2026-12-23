/*
 * The board revisions: telling them apart, and their GPIO maps
 * (hw/CHANGELOG.md has the table side by side)
 */
#include "hardware/gpio.h"
#include "pico/time.h"

#include "hw_rev_map.h"

/* The pin detect() reads. On 0.7, GP13 is the debug UART's RX, which
 * only J5 pin 1 reaches; a serial adapter there idles it high. On 0.8,
 * it is LT_TXEN_B, which R5 (4.7 k) pulls down, and which only U3's
 * enable input shares. No key and no USB line touches it on either
 * board.
 */
#define DETECT_PIN		13
/* How long the pad's pull-up gets to raise an open line before detect()
 * reads it
 */
#define DETECT_SETTLE_US	100

namespace HwRev {
	/* The GPIO numbers, one row per revision */
	static constexpr uint8_t MAPS[Rev_Count][TB_GPIO_COUNT] = {
		/* 0.7 */
		{
			0, 1, 2,		/* LT_TXD, LT_TXEN_A, LT_TXEN_B */
			3, 4,			/* LT_RXA, LT_RXB */
			5, 6,			/* ADB_RX, ADB_TX */
			7, 9,			/* PSW_RX, PSW_TX */
			26,			/* ADB_5V_SENSE */
			14, 15,			/* USB_DP, USB_DM */
			17, 16,			/* USB2_DP, USB2_DM */
			8, 22,			/* HOST_PWR, HOST_FLT */
			20, 21,			/* I2C_SDA, I2C_SCL */
			10, 11, 12, 27,		/* BTN_BACK, BTN_OK, BTN_NEXT, BTN_PREV */
			18, 19,			/* LED1, LED2 */
			28, 13,			/* DBG_TX, DBG_RX */
		},
		/* 0.8 */
		{
			11, 12, 13,		/* LT_TXD, LT_TXEN_A, LT_TXEN_B */
			9, 10,			/* LT_RXA, LT_RXB */
			8, 7,			/* ADB_RX, ADB_TX */
			22, 6,			/* PSW_RX, PSW_TX */
			26,			/* ADB_5V_SENSE */
			2, 3,			/* USB_DP, USB_DM */
			28, 27,			/* USB2_DP, USB2_DM */
			1, 0,			/* HOST_PWR, HOST_FLT */
			16, 17,			/* I2C_SDA, I2C_SCL */
			18, 19, 20, 21,		/* BTN_BACK, BTN_OK, BTN_NEXT, BTN_PREV */
			14, 15,			/* LED1, LED2 */
			4, 5,			/* DBG_TX, DBG_RX */
		},
	};

	/* Return true if map gives every TalkBox GPIO its own pin, and puts the
	 * pins that the code needs in a row in a row
	 */
	static constexpr bool map_ok(const uint8_t *map)
	{
		for (unsigned int i = 0; i < TB_GPIO_COUNT; i++)
			for (unsigned int j = i + 1; j < TB_GPIO_COUNT; j++)
				if (map[i] == map[j])
					return false;
		/* net/localtalk/tx.pio */
		if (map[TB_GPIO_LT_TXEN_A] != map[TB_GPIO_LT_TXD] + 1 ||
		    map[TB_GPIO_LT_TXEN_B] != map[TB_GPIO_LT_TXD] + 2)
			return false;
		/* usb_host_pico.cpp: PIO_USB_PINOUT_DPDM for J9, DMDP for J14 */
		if (map[TB_GPIO_USB_DM] != map[TB_GPIO_USB_DP] + 1 ||
		    map[TB_GPIO_USB2_DM] + 1 != map[TB_GPIO_USB2_DP])
			return false;
		return true;
	}

	static_assert(map_ok(MAPS[Rev_0_7]), "bad GPIO map for 0.7");
	static_assert(map_ok(MAPS[Rev_0_8]), "bad GPIO map for 0.8");

	/* 0.7's debug UART is UART0 (GP28, GP13), 0.8's is UART1 (GP4, GP5) */
	static const uint8_t DBG_UARTS[Rev_Count] = { 0, 1 };

	static Rev s_rev = Rev_0_7;

	/* Read GP13 with the pad's pull-up: 0.7 reads high, and on 0.8 R5 holds
	 * it low (about 0.3 V against the pull-up). Then put the pad back as the
	 * reset left it, with its pull-down. Only a serial adapter on 0.7's J5
	 * that holds its TX low, one without power for example, makes a 0.7
	 * look like a 0.8.
	 */
	void detect(void)
	{
		gpio_init(DETECT_PIN);
		gpio_pull_up(DETECT_PIN);
		busy_wait_us(DETECT_SETTLE_US);
		s_rev = gpio_get(DETECT_PIN) ? Rev_0_7 : Rev_0_8;
		gpio_pull_down(DETECT_PIN);
		gpio_deinit(DETECT_PIN);
	}

	const char *name(void)
	{
		switch (s_rev) {
		case Rev_0_7:
			return "0.7";
		case Rev_0_8:
			return "0.8";
		default:
			return "?";
		}
	}

	Rev rev(void)
	{
		return s_rev;
	}

	unsigned int gpio(TbGpio g)
	{
		return MAPS[s_rev][g];
	}

	unsigned int dbg_uart(void)
	{
		return DBG_UARTS[s_rev];
	}
};
