# TalkBox simulator: the firmware built for the desktop, with the display in
# a window (TDL_PLATFORM_SIM: SDL3, SDL3_ttf, fontconfig) and the serial console on the terminal.
#
#   make            build build/talkbox-sim (TDL_DEBUG=0 to build without
#                   TDL's debug checks, which are on by default; needs
#                   PICO_SDK_PATH, for pioasm, the first time)
#   make run        build and run it (TALKBOX_MAC=spec, egret or se: the
#                   simulated Mac on the ADB line, Egret by default; Ctrl-]
#                   switches the terminal between TalkBox's console and
#                   typing on the Mac)
#   make test       build and run the simulator's own tests (no SDL; needs
#                   PICO_SDK_PATH, for pioasm)
#   make scenario   build the scenario player, for comparing the ADB models
#   make clean

TOP	 = ..
TDL	 = $(TOP)/libs/TinyDevLib
BUILD	 = build

# Same version as the firmware, from the CMake project
VERSION	:= $(shell grep '^project' $(TOP)/CMakeLists.txt | grep -o '[0-9][0-9.]*')

SDL_CFLAGS := $(shell pkg-config --cflags sdl3 sdl3-ttf fontconfig)
SDL_LIBS   := $(shell pkg-config --libs sdl3 sdl3-ttf fontconfig)

# TDL's consistency checks (TDL_ASSERT), on unless TDL_DEBUG=0
TDL_DEBUG ?= 1

CXX	?= g++
CXXFLAGS = -std=gnu++17 -g -O2 \
	   -DSIM -DTDL_PLATFORM=TDL_PLATFORM_SIM -DTDL_INLINE_GPIO=TDL_GPIO_SIM \
	   -DTDL_SIM_SDL=1 -DTDL_DEBUG=$(TDL_DEBUG) \
	   -DTALKBOX_VERSION='"$(VERSION)"' \
	   -DPICO_NO_HARDWARE=1 -I$(TOP)/src/sim -I$(TOP)/src $(APP_INCS) -I$(BUILD) \
	   -I$(TDL) -I$(TOP)/fonts $(SDL_CFLAGS)
LDLIBS	 = $(SDL_LIBS) -lpthread

# The simulated world's models, on TDL's board (tdl_sim_board.h): the ADB
# line, the board's wiring, the Mac and device models
SIM_SRCS = adb_bus.cpp adb_pio_port.cpp lt_pair.cpp lt_driver.cpp scc_tx.cpp scc_rx.cpp \
	   adb_host.cpp adb_controller.cpp adb_manager.cpp adb_egret.cpp adb_se.cpp kbd_a9m.cpp \
	   sim_core1_guard.cpp

# TalkBox's ADB stack (src/adb) and LocalTalk
ADB_SRCS = adb_line_pio.cpp adb_engine.cpp adb_device.cpp adb_keyboard.cpp adb_mouse.cpp \
	   adb_power.cpp adb_recorder.cpp
LT_SRCS	 = rx.cpp tx.cpp frame.cpp engine.cpp log.cpp
NET_SRCS = skb.cpp wifi_known.cpp manager.cpp udp_bridge.cpp
AT_SRCS	 = elap.cpp aarp.cpp ddp.cpp rtmp.cpp nbp.cpp afp.cpp netinfo.cpp routes.cpp zones.cpp eth_port.cpp cable_port.cpp nat.cpp

# ADB's headers are included by name from the rest of src, the network's as net/...
APP_DIRS = $(TOP)/src/adb
APP_INCS = $(APP_DIRS:%=-I%)
APP_HDRS = $(wildcard $(TOP)/src/*.h $(APP_DIRS:%=%/*.h) $(TOP)/src/net/*.h $(TOP)/src/net/*/*.h)

APP_SRCS = main.cpp log_subsystems.cpp core1.cpp hid_device.cpp hid_manager.cpp hid2adb.cpp ui.cpp ui_bt.cpp ui_wifi.cpp icon_draw.cpp sim/sim_init.cpp sim/bt_sim.cpp sim/wifi_sim.cpp sim/at_eth_dev_sim.cpp sim/net_udp_sim.cpp \
	   sim/sim_adb.cpp sim/fake_hid.cpp sim/usb_host_sim.cpp panic.cpp $(ADB_SRCS:%=adb/%) $(NET_SRCS:%=net/%) $(AT_SRCS:%=net/appletalk/%) $(LT_SRCS:%=net/localtalk/%) \
	   $(SIM_SRCS:%=sim/%)
TDL_SRCS = tdl_image.cpp tdl_pen.cpp tdl_text.cpp tdl_page.cpp tdl_list_page.cpp tdl_edit_page.cpp \
	   tdl_event.cpp tdl_poll.cpp tdl_event_gpio.cpp tdl_shared_queue.cpp \
	   tdl_async_event.cpp tdl_flash_linux.cpp tdl_kvstore.cpp \
	   tdl_platform_linux.cpp tdl_platform_sim.cpp tdl_sim_sdl.cpp \
	   tdl_disp_sim.cpp tdl_gpio_sim.cpp tdl_sim_sched.cpp tdl_core_thread.cpp \
	   tdl_interrupt.cpp tdl_interrupt_gpio_sim.cpp tdl_timer.cpp tdl_timer_sim.cpp \
	   tdl_flash.cpp tdl_crc32.cpp tdl_ina226.cpp tdl_shared_ring.cpp tdl_log.cpp \
	   $(RP2040_SRCS)

# The simulated chip, in TDL: the RP2040 or RP2350 and its PIO. pioasm's
# headers are built with PICO_NO_HARDWARE: their instructions only, no SDK
RP2040_SRCS = tdl_sim_board.cpp tdl_rp2040_sim.cpp tdl_pio_rp2040_sim.cpp

# The icons, drawn as text in src/icons/, are generated into icons.cpp
ICONS	 = $(wildcard $(TOP)/src/icons/*.txt)
MKICONS	 = $(TOP)/tools/mkicons.py

SRCS	 = $(APP_SRCS:%=$(TOP)/src/%) $(BUILD)/icons.cpp $(TDL_SRCS:%=$(TDL)/%)

.PHONY: all run test scenario clean

all: $(BUILD)/talkbox-sim

$(BUILD)/icons.cpp: $(MKICONS) $(ICONS)
	@mkdir -p $(BUILD)
	python3 -I $(MKICONS) -o $@ $(ICONS)

$(BUILD)/talkbox-sim: $(SRCS) $(BUILD)/adb.pio.h $(BUILD)/rx.pio.h $(BUILD)/tx.pio.h \
		$(APP_HDRS) $(wildcard $(TOP)/src/sim/*.h $(TDL)/*.h tests/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ $(SRCS) $(LDLIBS)

run: $(BUILD)/talkbox-sim
	$(BUILD)/talkbox-sim

# pioasm, built from the Pico SDK (PICO_SDK_PATH, as for the firmware),
# turns .pio programs into headers. Version 0: the PIO emulator runs
# version 0 programs only, and they load on both chips.
PIOASM	 = $(BUILD)/pioasm-build/pioasm
PIO_VERSION = 0
SDK_VERSION = $(shell sed -n 's/^ *set(PICO_SDK_VERSION_\(MAJOR\|MINOR\|REVISION\) \([0-9]*\))$$/\2/p' \
		$(PICO_SDK_PATH)/pico_sdk_version.cmake | paste -sd.)

$(PIOASM):
	@test -n "$(PICO_SDK_PATH)" || { echo "PICO_SDK_PATH is not set"; exit 1; }
	cmake -S $(PICO_SDK_PATH)/tools/pioasm -B $(BUILD)/pioasm-build \
		-DCMAKE_BUILD_TYPE=Release -DPIOASM_VERSION_STRING=$(SDK_VERSION)
	cmake --build $(BUILD)/pioasm-build

$(BUILD)/%.pio.h: $(TOP)/src/adb/%.pio | $(PIOASM)
	$(PIOASM) -o c-sdk -v $(PIO_VERSION) $< $@

$(BUILD)/%.pio.h: $(TOP)/src/net/localtalk/%.pio | $(PIOASM)
	$(PIOASM) -o c-sdk -v $(PIO_VERSION) $< $@

$(BUILD)/%.pio.h: tests/%.pio | $(PIOASM)
	$(PIOASM) -o c-sdk -v $(PIO_VERSION) $< $@

# The simulator's own tests: its time, the ADB line, the PIO emulator,
# the Mac and keyboard models, and TalkBox's ADB stack (the line driver
# and its PIO programs, the engine, the keyboard, the mouse, hid2adb).
TEST_CXXFLAGS = -std=gnu++17 -g -O2 -DSIM -DTDL_PLATFORM=TDL_PLATFORM_SIM -DTDL_DEBUG=1 \
	   -DTDL_INLINE_GPIO=TDL_GPIO_SIM \
	   -DPICO_NO_HARDWARE=1 -I$(TOP)/src/sim -I$(TOP)/src $(APP_INCS) -I$(BUILD) \
	   -I$(TDL) -I$(TDL)/tests
TEST_SRCS = $(SIM_SRCS:%=$(TOP)/src/sim/%) $(TOP)/src/adb/adb_line_pio.cpp $(TOP)/src/adb/adb_engine.cpp \
	   $(TOP)/src/adb/adb_device.cpp $(TOP)/src/adb/adb_keyboard.cpp $(TOP)/src/adb/adb_mouse.cpp \
	   $(TOP)/src/adb/adb_recorder.cpp $(TOP)/src/hid_device.cpp $(TOP)/src/hid_manager.cpp \
	   $(TOP)/src/hid2adb.cpp $(TOP)/src/net/skb.cpp \
	   $(LT_SRCS:%=$(TOP)/src/net/localtalk/%) \
	   $(AT_SRCS:%=$(TOP)/src/net/appletalk/%) \
	   $(TDL)/tdl_poll.cpp $(TDL)/tdl_log.cpp $(TDL)/tdl_shared_ring.cpp $(TDL)/tdl_event.cpp $(TDL)/tdl_async_event.cpp $(TDL)/tdl_shared_queue.cpp \
	   $(TDL)/tdl_sim_sched.cpp $(TDL)/tdl_platform_sim.cpp $(TDL)/tdl_platform_linux.cpp \
	   $(TDL)/tdl_gpio_sim.cpp \
	   $(TOP)/src/sim/at_eth_dev_sim.cpp \
	   $(TDL)/tdl_core_thread.cpp $(TDL)/tdl_interrupt.cpp $(TDL)/tdl_timer.cpp \
	   $(TDL)/tdl_timer_sim.cpp $(TDL)/tdl_interrupt_gpio_sim.cpp $(TDL)/tdl_event_gpio.cpp \
	   $(RP2040_SRCS:%=$(TDL)/%)
TEST_PIO = $(BUILD)/adb.pio.h $(BUILD)/rx.pio.h $(BUILD)/tx.pio.h $(BUILD)/test_pio.pio.h
TESTS	 = test_sim_bus test_pio_sim test_adb_models test_adb_line test_adb_engine test_adb_keyboard \
	   test_adb_mouse test_hid2adb test_lt_rx test_lt_tx test_lt_engine test_skb test_at_packet test_aarp test_netinfo test_routes test_eth_port test_cable_port test_nat test_wifi test_net test_lt_bridge

test: $(TESTS:%=$(BUILD)/%)
	@# Run in $(BUILD): the tests write their traces there
	@for t in $(^F); do echo "== $$t"; (cd $(BUILD) && ./$$t) || exit 1; done

$(BUILD)/test_%: tests/test_%.cpp $(TEST_SRCS) $(TEST_PIO) \
		$(APP_HDRS) $(wildcard $(TOP)/src/sim/*.h $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $< $(TEST_SRCS)

# Wi-Fi without the radio: the saved networks and the simulator's fake, on a KVStore
WIFI_TEST_SRCS = $(TEST_SRCS) $(TOP)/src/net/wifi_known.cpp $(TOP)/src/sim/wifi_sim.cpp \
	   $(TDL)/tdl_kvstore.cpp $(TDL)/tdl_flash.cpp $(TDL)/tdl_flash_linux.cpp $(TDL)/tdl_crc32.cpp

$(BUILD)/test_wifi: tests/test_wifi.cpp $(WIFI_TEST_SRCS) $(TEST_PIO) $(APP_HDRS) \
		$(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $< $(WIFI_TEST_SRCS)

# The simulator's Net, on the host's sockets
NET_TEST_SRCS = $(TEST_SRCS) $(TOP)/src/sim/net_udp_sim.cpp

$(BUILD)/test_lt_bridge: tests/test_lt_bridge.cpp $(NET_TEST_SRCS) $(TOP)/src/net/udp_bridge.cpp \
		$(TEST_PIO) $(APP_HDRS) $(wildcard $(TOP)/src/sim/*.h $(TDL)/*.h tests/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $< $(NET_TEST_SRCS) $(TOP)/src/net/udp_bridge.cpp

$(BUILD)/test_net: tests/test_net.cpp $(NET_TEST_SRCS) $(TEST_PIO) $(APP_HDRS) $(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $< $(NET_TEST_SRCS)

# The line driver alone: the test compiles the driver's source itself, against a stand-in
# engine (tests/line_stub/adb_engine.h)
LINE_TEST_SRCS = $(filter-out $(TOP)/src/adb/adb_line_pio.cpp \
		   $(TOP)/src/adb/adb_engine.cpp $(TOP)/src/adb/adb_device.cpp \
		   $(TOP)/src/adb/adb_keyboard.cpp $(TOP)/src/adb/adb_mouse.cpp \
		   $(TOP)/src/adb/adb_recorder.cpp $(TOP)/src/hid_device.cpp $(TOP)/src/hid_manager.cpp \
	   $(TOP)/src/hid2adb.cpp, \
		   $(TEST_SRCS))

$(BUILD)/test_adb_line: tests/test_adb_line.cpp $(TOP)/src/adb/adb_line_pio.cpp $(LINE_TEST_SRCS) $(TEST_PIO) \
		$(APP_HDRS) $(wildcard $(TOP)/src/sim/*.h $(TDL)/*.h tests/*.h tests/line_stub/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $< $(LINE_TEST_SRCS)

# Plays a scenario file against the keyboard models, for comparing them
# with other simulations (see tests/adb_scenario.cpp)
scenario: $(BUILD)/adb_scenario

$(BUILD)/adb_scenario: tests/adb_scenario.cpp $(TEST_SRCS) $(TEST_PIO) \
		$(wildcard $(TOP)/src/sim/*.h $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $< $(TEST_SRCS)

clean:
	rm -rf $(BUILD)
