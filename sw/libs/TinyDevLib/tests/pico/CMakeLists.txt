# Compile-only check that TDL builds for the Pico. The resulting firmware
# isn't meant to be flashed (though it would try to bring up an SSD1306
# on the board's default I2C pins).
cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

if (NOT PICO_SDK_PATH)
  set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(tdl_pico_build C CXX ASM)
pico_sdk_init()

set(TDL ${CMAKE_CURRENT_LIST_DIR}/../..)

add_executable(tdl_pico_build
  main.cpp
  ${TDL}/tdl_image.cpp
  ${TDL}/tdl_pen.cpp
  ${TDL}/tdl_text.cpp
  ${TDL}/tdl_event.cpp
  ${TDL}/tdl_poll.cpp
  ${TDL}/tdl_page.cpp
  ${TDL}/tdl_list_page.cpp
  ${TDL}/tdl_event_gpio.cpp
  ${TDL}/tdl_shared_queue.cpp
  ${TDL}/tdl_async_event.cpp
  ${TDL}/tdl_core_rp2040.cpp
  ${TDL}/tdl_interrupt.cpp
  ${TDL}/tdl_interrupt_gpio_rp2040.cpp
  ${TDL}/tdl_timer.cpp
  ${TDL}/tdl_timer_rp2040.cpp
  ${TDL}/tdl_pio_rp2040.cpp
  ${TDL}/tdl_disp_SSD1306.cpp
  ${TDL}/tdl_disp_SH1106.cpp
  ${TDL}/tdl_i2c_detect.cpp
  ${TDL}/tdl_disp_spi_common.cpp
  ${TDL}/tdl_disp_SSD1351.cpp
  ${TDL}/tdl_disp_ILI9341.cpp
  ${TDL}/tdl_i2c_rp2040.cpp
  ${TDL}/tdl_spi_rp2040.cpp
  ${TDL}/tdl_flash_rp2040.cpp
  ${TDL}/tdl_kvstore.cpp
)
target_include_directories(tdl_pico_build PRIVATE ${TDL})
target_compile_definitions(tdl_pico_build PRIVATE
  TDL_PLATFORM=TDL_PLATFORM_RP2040
  TDL_INLINE_GPIO=TDL_GPIO_RP2040
)
target_link_libraries(tdl_pico_build pico_stdlib pico_multicore pico_rand hardware_pio hardware_i2c hardware_spi
  hardware_flash pico_flash)
