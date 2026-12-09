/*
 * Compile-only check: references every driver so that they all get
 * compiled and linked for the Pico.
 */
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include "hardware/spi.h"

#include "tdl_i2c_rp2040.h"
#include "tdl_spi_rp2040.h"
#include "tdl_gpio.h"
#include "tdl_text.h"
#include "tdl_disp_SSD1306.h"
#include "tdl_disp_SH1106.h"
#include "tdl_disp_SSD1351.h"
#include "tdl_disp_ILI9341.h"
#include "tdl_shared_word.h"
#include "tdl_spinlock.h"

/* A shared word's changes, built for the chip: on the RP2040, which has
 * no atomic instructions, through pico_atomic
 */
struct CheckState {
	uint32_t	epoch : 7;
	uint32_t	leds : 3;
};
static Tdl::SharedWord<> s_word;
static Tdl::SharedWord<CheckState> s_state;

uint32_t tdl_shared_word_check()
{
	s_word.update([](uint32_t &v) { v |= 1; });
	s_word.compare_exchange(1, 2);
	s_state.update([](CheckState &v) { v.epoch++; });
	return s_word.exchange(0) | s_state.load().epoch;
}

/* A critical section between the cores, on the SDK's spinlocks */
uint32_t tdl_spinlock_check()
{
	static Tdl::Spinlock lock;
	static uint32_t count;
	Tdl::SpinlockGuardIrq g(&lock);

	return ++count;
}

/* Looked at in the disassembly: must return false */
bool tdl_invalid_pin_is_valid()
{
	return Tdl::GPIOPin::INVALID().is_valid();
}

int main()
{
	i2c_init(i2c_default, 400000);
	gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
	gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
	gpio_pull_up(PICO_DEFAULT_I2C_SDA_PIN);
	gpio_pull_up(PICO_DEFAULT_I2C_SCL_PIN);

	if (!tdl_shared_word_check())
		return 1;

	Tdl::I2CDevRP2040 i2c(0x3c, i2c_default);
	Tdl::DispSSD1306 oled(&i2c);
	Tdl::DispSH1106 oled2(&i2c);

	Tdl::SPIDevRP2040 spi(PICO_DEFAULT_SPI_CSN_PIN, spi_default);
	Tdl::GPIOPin dc(Tdl::GPIOPinRP2040(20, Tdl::gpio_output));
	Tdl::DispSSD1351 colour(&spi, dc);
	Tdl::DispILI9341 lcd(&spi, dc);

	if (spi.configure() < 0 || oled.setup() < 0)
		return 1;
	oled2.setup();
	colour.setup();
	lcd.setup();

	for (int i = 0; i < 64; i++)
		oled.set_pixel(i * 2, i, 1);
	oled.refresh();

	Tdl::Pixmap *pm = Tdl::Pixmap::alloc(8, 8, Tdl::fmt_16bpp);
	colour.draw_image(pm, -2, -2);
	lcd.draw_image(pm, 236, 316);

	while (true)
		sleep_ms(1000);
}
