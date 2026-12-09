# Host tests for TDL. Nothing here needs hardware.
#
#   make            build and run the host tests (under valgrind if present)
#   make linux      compile the Linux backends (compile only)
#   make pico       cross-build everything usable on the Pico (compile only)
#   make clean
#
# "make pico" needs PICO_SDK_PATH, and takes PICO_BOARD (default: pico).

TDL	 = ..
BUILD	 = build

CXX	?= g++
CXXFLAGS = -std=gnu++17 -g -O1 -pthread -DTDL_PLATFORM=linux -DTDL_DEBUG -I$(TDL) -I.

# tdl_text.cpp is listed before tdl_image.cpp on purpose: the text test
# relies on that link order to catch pixmap accessors that are not
# declared in tdl_image.h (see test_core.cpp).
TDL_SRCS = tdl_text.cpp tdl_image.cpp tdl_pen.cpp tdl_event.cpp tdl_poll.cpp \
	   tdl_page.cpp tdl_list_page.cpp tdl_event_gpio.cpp tdl_shared_queue.cpp \
	   tdl_async_event.cpp tdl_kvstore.cpp tdl_flash_linux.cpp \
	   tdl_disp_SSD1306.cpp tdl_disp_SH1106.cpp tdl_i2c_detect.cpp \
	   tdl_disp_spi_common.cpp tdl_disp_SSD1351.cpp tdl_disp_ILI9341.cpp \
	   tdl_core_thread.cpp tdl_flash.cpp tdl_crc32.cpp tdl_shared_ring.cpp tdl_log.cpp

# Compile-only check. tdl_gpio_linux.cpp is left out: it is written for
# libgpiod 1.x and needs that version installed.
LINUX_SRCS = tdl_platform_linux.cpp tdl_i2c_linux.cpp tdl_spi_linux.cpp

# The simulator platform's parts that don't need SDL (TDL_SIM_SDL off,
# the default), for test_sim
SIM_SRCS = tdl_platform_linux.cpp tdl_platform_sim.cpp tdl_gpio_sim.cpp \
	   tdl_event.cpp tdl_poll.cpp tdl_shared_queue.cpp tdl_async_event.cpp \
	   tdl_event_gpio.cpp tdl_sim_sched.cpp tdl_core_thread.cpp tdl_interrupt.cpp \
	   tdl_interrupt_gpio_sim.cpp tdl_timer.cpp tdl_timer_sim.cpp tdl_sim_board.cpp

TESTS	 = test_ssd1306 test_core test_sim test_simtime test_board test_irq test_kvstore \
	   test_simple_hash_table test_endian test_shared_ring
FAKES	 = check.h fake_ssd1306.h fake_spi_display.h

VALGRIND ?= $(shell command -v valgrind >/dev/null 2>&1 && \
		echo valgrind -q --leak-check=full --error-exitcode=9 \
		--child-silent-after-fork=yes)

PICO_BOARD ?= pico

.PHONY: check linux pico clean

check: $(TESTS:%=$(BUILD)/%)
	@# Run in $(BUILD), so that core dumps (vgcore.* under valgrind) land there
	@for t in $(^F); do echo "== $$t"; (cd $(BUILD) && $(VALGRIND) ./$$t) || exit 1; done

# Built for the simulator platform instead of Linux
$(BUILD)/test_sim: test_sim.cpp check.h $(SIM_SRCS:%=$(TDL)/%) $(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(subst -DTDL_PLATFORM=linux,-DTDL_PLATFORM=TDL_PLATFORM_SIM,$(CXXFLAGS)) \
		-o $@ $< $(SIM_SRCS:%=$(TDL)/%)

# The board, on the simulator platform too
$(BUILD)/test_board: test_board.cpp check.h $(SIM_SRCS:%=$(TDL)/%) $(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(subst -DTDL_PLATFORM=linux,-DTDL_PLATFORM=TDL_PLATFORM_SIM,$(CXXFLAGS)) \
		-o $@ $< $(SIM_SRCS:%=$(TDL)/%)

# The simulator's interrupts
$(BUILD)/test_irq: test_irq.cpp check.h $(SIM_SRCS:%=$(TDL)/%) $(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(subst -DTDL_PLATFORM=linux,-DTDL_PLATFORM=TDL_PLATFORM_SIM,$(CXXFLAGS)) \
		-o $@ $< $(SIM_SRCS:%=$(TDL)/%)

# The same, with the simulated clock as the default one
$(BUILD)/test_simtime: test_simtime.cpp check.h $(SIM_SRCS:%=$(TDL)/%) $(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(subst -DTDL_PLATFORM=linux,-DTDL_PLATFORM=TDL_PLATFORM_SIM -DTDL_SIM_SIMULATED_TIME=1,$(CXXFLAGS)) \
		-o $@ $< $(SIM_SRCS:%=$(TDL)/%)

$(BUILD)/%: %.cpp $(FAKES) $(TDL_SRCS:%=$(TDL)/%) $(wildcard $(TDL)/*.h)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ $< $(TDL_SRCS:%=$(TDL)/%)

linux:
	@for f in $(LINUX_SRCS); do \
		echo "== $$f"; \
		$(CXX) $(CXXFLAGS) -fsyntax-only $(TDL)/$$f || exit 1; \
	done

pico:
	@test -n "$(PICO_SDK_PATH)" || { echo "PICO_SDK_PATH is not set"; exit 1; }
	cmake -S pico -B $(BUILD)/pico-$(PICO_BOARD) \
		-DPICO_SDK_PATH=$(PICO_SDK_PATH) -DPICO_BOARD=$(PICO_BOARD)
	cmake --build $(BUILD)/pico-$(PICO_BOARD) -j

clean:
	rm -rf $(BUILD)
