cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Pico version: For now Pico 2W
set(PICO_BOARD pico2_w)

# Extra components used by the project
set(TALKBOX_LIBS ${CMAKE_CURRENT_LIST_DIR}/libs)

# Pico-PIO-USB host for HID devices.
#
# The Pico's own USB is used for optional power supply, debug console
# and alternative config console in absence of the screen & buttons.
option(TALKBOX_USB_HOST_PIO "PIO USB host for HID devices" OFF)
if (TALKBOX_USB_HOST_PIO AND NOT DEFINED PICO_PIO_USB_PATH)
  set(PICO_PIO_USB_PATH ${TALKBOX_LIBS}/Pico-PIO-USB)
endif()

# TinyUSB uses "LOG" to define it's own logging. Set it globally for
# now (ideally limit it to TinyUSB own files).
# For now: devices attached, enumeration retries, failed assertions
if (TALKBOX_USB_HOST_PIO AND NOT DEFINED LOG)
  set(LOG 1)
endif()

# initialise the Raspberry Pi Pico SDK
# Note: this must happen before project()
include(pico_sdk_import.cmake)

project(talkbox VERSION 0.5)

pico_sdk_init()

# The icons are drawn as ASCII text in src/icons/* ... We use those
# source files to generate icons.cpp which contains the binary
# representation
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB ICON_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/src/icons/*.txt)
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/icons.cpp
  COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_LIST_DIR}/tools/mkicons.py
          -o ${CMAKE_CURRENT_BINARY_DIR}/generated/icons.cpp ${ICON_SOURCES}
  DEPENDS ${CMAKE_CURRENT_LIST_DIR}/tools/mkicons.py ${ICON_SOURCES}
  COMMENT "Generating icons.cpp"
)

# Add TinyDevLib
set(TDL_SOURCES
  ${TALKBOX_LIBS}/TinyDevLib/tdl_image.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_pen.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_text.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_page.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_list_page.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_edit_page.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_event.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_event_gpio.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_poll.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_async_event.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_shared_queue.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_disp_SSD1306.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_disp_SH1106.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_i2c_detect.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_i2c_rp2040.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_ina226.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_flash.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_flash_rp2040.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_kvstore.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_core_rp2040.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_interrupt.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_timer.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_timer_rp2040.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_pio_rp2040.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_crc32.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_shared_ring.cpp
  ${TALKBOX_LIBS}/TinyDevLib/tdl_log.cpp
)

# Sources. What runs from RAM comes first (ld/README): of the copies of
# an inline function the objects carry, the linker keeps the first one's.
add_executable(talkbox
  ${TDL_SOURCES}
  src/adb/adb_line_pio.cpp
  src/adb/adb_engine.cpp
  src/adb/adb_device.cpp
  src/adb/adb_keyboard.cpp
  src/adb/adb_mouse.cpp
  src/net/localtalk/rx.cpp
  src/net/localtalk/tx.cpp
  src/net/localtalk/frame.cpp
  src/net/localtalk/engine.cpp
  src/net/skb.cpp
  src/core1.cpp
  src/core1_guard.cpp
  src/main.cpp
  src/log_subsystems.cpp
  src/pico_init.cpp
  src/ui.cpp
  src/ui_bt.cpp
  src/ui_wifi.cpp
  src/net/wifi_known.cpp
  src/net/wifi_pico.cpp
  src/net/appletalk/eth_dev_pico.cpp
  src/net/appletalk/elap.cpp
  src/net/appletalk/aarp.cpp
  src/net/appletalk/ddp.cpp
  src/net/appletalk/rtmp.cpp
  src/net/appletalk/nbp.cpp
  src/net/appletalk/afp.cpp
  src/net/appletalk/netinfo.cpp
  src/net/appletalk/routes.cpp
  src/net/appletalk/zones.cpp
  src/net/appletalk/eth_port.cpp
  src/net/appletalk/cable_port.cpp
  src/net/appletalk/nat.cpp
  src/net/udp_pico.cpp
  src/net/manager.cpp
  src/net/udp_bridge.cpp
  src/icon_draw.cpp
  src/bt_pico/core.cpp
  src/bt_pico/known.cpp
  src/bt_pico/scan.cpp
  src/bt_pico/pair.cpp
  src/bt_pico/connect.cpp
  src/bt_pico/hid.cpp
  src/hid_device.cpp
  src/hid_manager.cpp
  src/hid2adb.cpp
  src/net/localtalk/log.cpp
  src/adb/adb_power.cpp
  src/adb/adb_recorder.cpp
  src/panic.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/generated/icons.cpp
)

# Configure TDL for the Pico
add_compile_definitions(TDL_PLATFORM=TDL_PLATFORM_RP2040)
# Enable TinyDevLib fast path for RP2040
add_compile_definitions(TDL_INLINE_GPIO=TDL_GPIO_RP2040)
# Add TDL includes
target_include_directories(talkbox PRIVATE ${TALKBOX_LIBS}/TinyDevLib)
# The application's headers, for the generated icons.cpp
target_include_directories(talkbox PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src)
# The ADB headers, included by name from the rest of src; the network ones are
# included as net/...
target_include_directories(talkbox PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/src/adb
)
# The fonts, one folder each (fonts/README)
target_include_directories(talkbox PRIVATE ${CMAKE_CURRENT_LIST_DIR}/fonts)

# btstack_config.h, lwipopts.h
target_include_directories(talkbox PRIVATE ${CMAKE_CURRENT_LIST_DIR}/config)

# Other misc definitions
target_compile_definitions(talkbox PRIVATE
    TALKBOX_VERSION="${PROJECT_VERSION}"
    # The pico2_w default UART pins (GP0/GP1) are LocalTalk on TalkBox,
    # the debug console UART is on J5
    PICO_DEFAULT_UART=0
    PICO_DEFAULT_UART_TX_PIN=28
    PICO_DEFAULT_UART_RX_PIN=13
    # Core 1 never touches flash once initialized (src/core1_guard.h): core 0
    # writes flash (Bluetooth's pairing keys) without pausing it
    PICO_FLASH_ASSUME_CORE1_SAFE=1
)

# Which cores run localtalk and PIO USB. Defaults in src/placement.h
if (DEFINED TALKBOX_LT_CORE)
  target_compile_definitions(talkbox PRIVATE TALKBOX_LT_CORE=${TALKBOX_LT_CORE})
endif()
if (DEFINED TALKBOX_USB_CORE)
  target_compile_definitions(talkbox PRIVATE TALKBOX_USB_CORE=${TALKBOX_USB_CORE})
endif()

# The SDK stdio console is currently on the Pico's USB
pico_enable_stdio_usb(talkbox 1)
pico_enable_stdio_uart(talkbox 0)
# Room for the console's bursts: with TinyUSB's 64 bytes, each line kept printf waiting
# for the USB frames, 1 ms each, and the loop with it
target_compile_definitions(talkbox PRIVATE CFG_TUD_CDC_TX_BUFSIZE=4096)

# PIO USB configuration
if (TALKBOX_USB_HOST_PIO)
  if (NOT TARGET tinyusb_pico_pio_usb)
    message(FATAL_ERROR "TALKBOX_USB_HOST_PIO: No Pico-PIO-USB at ${PICO_PIO_USB_PATH}")
  endif()
  target_compile_definitions(talkbox PRIVATE TALKBOX_USB_HOST_PIO=1)

  # When linking TinyUSB Host, the standard pico_stdio_usb doesn't enable
  # all of it's feature by default. We need to re-enable them here:
  target_compile_definitions(talkbox PRIVATE
    PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=1
    PICO_STDIO_USB_ENABLE_TINYUSB_INIT=1
    PICO_STDIO_USB_ENABLE_IRQ_BACKGROUND_TASK=1
  )
  # The same for rebooting through the OTG USB via picotool. The reset interface,
  # the magic baud rate, and the descriptor that lets Windows bind the interface
  # (number 2 in pico_stdio_usb's descriptors) need to be re-enabled here.
  target_compile_definitions(talkbox PRIVATE
    PICO_ENABLE_USB_RESET_VIA_VENDOR_INTERFACE=1
    PICO_ENABLE_USB_RESET_VIA_BAUD_RATE=1
    PICO_USB_RESET_SUPPORT_MS_OS_20_DESCRIPTOR=1
    PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF=2
  )
  target_include_directories(talkbox PRIVATE ${CMAKE_CURRENT_LIST_DIR}/config/usb_host)
  target_link_libraries(talkbox tinyusb_host tinyusb_pico_pio_usb)
  target_sources(talkbox PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/usb_host_pico.cpp)
else()
  target_compile_definitions(talkbox PRIVATE TALKBOX_USB_HOST_PIO=0)
endif()

# Setup ADB PIO
pico_generate_pio_header(talkbox ${CMAKE_CURRENT_LIST_DIR}/src/adb/adb.pio)
pico_generate_pio_header(talkbox ${CMAKE_CURRENT_LIST_DIR}/src/net/localtalk/rx.pio)
pico_generate_pio_header(talkbox ${CMAKE_CURRENT_LIST_DIR}/src/net/localtalk/tx.pio)

# Add pico_stdlib library which aggregates commonly used features
target_link_libraries(talkbox pico_stdlib hardware_i2c hardware_pio pico_rand pico_multicore
  hardware_exception hardware_watchdog hardware_flash pico_flash hardware_adc)

# Bluetooth: Classic and BLE HID hosts (BTstack) on the CYW43, and Wi-Fi with
# lwIP (config/lwipopts.h), all in the CYW43's background async context
target_link_libraries(talkbox
  pico_cyw43_arch_lwip_threadsafe_background
  pico_btstack_cyw43
  pico_btstack_classic
  pico_btstack_ble
)
# The ADB flight recorder, and its live log on the console ("[adb]"
# lines): a debug feature, to turn off in production builds
option(TALKBOX_ADB_LOG "ADB flight recorder and live log" ON)
target_compile_definitions(talkbox PRIVATE ADB_RECORDER=$<BOOL:${TALKBOX_ADB_LOG}>)

# For testing Bluetooth: BTstack dumps every HCI packet, and its info
# log, on the console (-DTALKBOX_BT_DUMP=ON). This is *VERY* verbose.
option(TALKBOX_BT_DUMP "Bluetooth packet dump and BTstack log on the console" OFF)
if (TALKBOX_BT_DUMP)
  target_compile_definitions(talkbox PRIVATE WANT_HCI_DUMP=1 TALKBOX_BT_DUMP=1)
endif()

# All of TinyDevLib in RAM: see ld/README
pico_add_linker_script_override_path(talkbox ${CMAKE_CURRENT_LIST_DIR}/ld
  FILES default_text_excludes.incl default_rodata_excludes.incl)

# create map/bin/hex/uf2 file in addition to ELF.
pico_add_extra_outputs(talkbox)

# Run a script that tries to verify that code running on Core 1 doesn't
# access the flash once initialized. This isn't 100% fool proof but does
# provide at least some guard rails.
add_custom_command(TARGET talkbox POST_BUILD
  COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_LIST_DIR}/tools/check_core1_ram.py
          --objdump ${CMAKE_OBJDUMP} $<TARGET_FILE:talkbox>
  COMMENT "Checking that core 1 stays off flash"
  VERBATIM
)

