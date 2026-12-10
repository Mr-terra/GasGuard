# GasGuard build system (GNU make).
# Run inside WSL2 (Ubuntu) from the repository root: `make check`.
# Targets are described in CLAUDE.md ("Commands").

CC        ?= gcc
AVR_CC    ?= avr-gcc
PYTHON    ?= python3

BUILD     := build
TEST_DIR  := tests
UNITY_DIR := third_party/unity

# Layer folders at the repository root (docs/02-architecture.md §1).
# main.c sits at the root too; it is the only file outside these folders.
MODULE_DIRS := common hal app services drivers

# Compiler flags from docs/04-coding-standard.md section 1.
STD_FLAGS  := -std=c99
WARN_FLAGS := -Wall -Wextra -Werror -Wpedantic -Wconversion -Wsign-conversion \
              -Wshadow -Wcast-qual -Wstrict-prototypes -Wmissing-prototypes \
              -Wundef -Wswitch-enum
INCLUDES   := -I. -I$(UNITY_DIR)

HOST_CFLAGS := $(STD_FLAGS) $(WARN_FLAGS) $(INCLUDES) -O0 -g \
               --coverage -fsanitize=address,undefined

# Host code: the layer folders minus the board drivers (*_avr.c), which the PC never builds.
LIB_SRCS   := $(shell find $(MODULE_DIRS) -name '*.c' -not -name '*_avr.c' 2>/dev/null)
UNITY_SRCS := $(UNITY_DIR)/unity.c
# Every project header: a change in one rebuilds the test binaries and the firmware,
# so a test never runs, and a board is never flashed, with stale constants.
LIB_HDRS   := $(shell find $(MODULE_DIRS) -name '*.h' 2>/dev/null)
TEST_SRCS  := $(shell find $(TEST_DIR) -name 'test_*.c' 2>/dev/null)
TEST_BINS  := $(addprefix $(BUILD)/test/,$(basename $(notdir $(TEST_SRCS))))

# AVR firmware: main.c plus the layer folders minus the host fakes.
AVR_MCU    := atmega328p
AVR_FLAGS  := -mmcu=$(AVR_MCU) -DF_CPU=16000000UL $(STD_FLAGS) $(WARN_FLAGS) \
              $(INCLUDES) -Os -ffunction-sections -fdata-sections -Wl,--gc-sections
AVR_SRCS   := main.c $(shell find $(MODULE_DIRS) -name '*.c' -not -name '*_fake.c' 2>/dev/null)
AVR_ELF    := $(BUILD)/avr/gasguard.elf
AVR_HEX    := $(BUILD)/avr/gasguard.hex

# Memory budget (REQ-NFR-005): flash <= 80 % of 32 KB, RAM <= 60 % of 2 KB.
FLASH_BUDGET := 26214
RAM_BUDGET   := 1228

# Public headers, each checked alone for self-containment.
HEADERS      := $(shell find $(MODULE_DIRS) -name '*.h' 2>/dev/null)
COVERAGE_DIR := $(BUILD)/coverage

.PHONY: all test check lint coverage avr avr-bench avr-sim avr-recal sim-test size trace mutation clean

all: test

# Each test file is linked with the host library code and Unity, then run.
# Warning-free build and run of every host test (REQ-NFR-003: -Wall -Wextra -Werror and the extra flags).
# @req REQ-NFR-003
# @verifies REQ-NFR-003
test: $(TEST_BINS) sim-test
	@rm -f $(BUILD)/test/*.gcda # stale coverage counters from older runs
	@for t in $(TEST_BINS); do echo "== $$t"; ./$$t || exit 1; done

vpath %.c $(sort $(dir $(TEST_SRCS)))

# The bench tool is outside the layer folders (never in `make avr`): its test also links bench/bench.c.
$(BUILD)/test/test_bench: $(TEST_DIR)/bench/test_bench.c bench/bench.c bench/bench.h $(LIB_SRCS) $(UNITY_SRCS) $(LIB_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(filter %.c,$^) -o $@

$(BUILD)/test/%: %.c $(LIB_SRCS) $(UNITY_SRCS) $(LIB_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(filter %.c,$^) -o $@

# Static gates (docs/04-coding-standard.md §6): MISRA and clang-tidy, no AVR header in
# app/services (R20), no dynamic memory. Any finding fails the build.
# @req REQ-NFR-001 REQ-NFR-002 REQ-SAF-010
# @verifies REQ-NFR-001 REQ-NFR-002 REQ-SAF-010
lint:
	cppcheck --enable=all --addon=misra --error-exitcode=1 --std=c99 \
	         --suppress=missingIncludeSystem --inline-suppr -I. $(MODULE_DIRS) bench $(TEST_DIR)
	clang-tidy --warnings-as-errors='*' $(LIB_SRCS) bench/bench.c -- $(STD_FLAGS) $(INCLUDES)
	lizard -C 10 -L 60 -w $(MODULE_DIRS) bench
	@if grep -rn '<avr/' app services 2>/dev/null; then \
	    echo "R20: app/ and services/ must not include AVR headers"; exit 1; fi
	@if grep -rnE '\b(malloc|calloc|realloc|free)[[:space:]]*\(' app services hal drivers main.c 2>/dev/null; then 	    echo "SAF-010: no dynamic memory allocation"; exit 1; fi
	@for h in $(HEADERS); do \
	    printf '#include "%s"\n' "$$h" | $(CC) $(HOST_CFLAGS) -fsyntax-only -x c - || exit 1; done

# Line coverage report (REQ-NFR-004).
# @req REQ-NFR-004
# @verifies REQ-NFR-004
coverage: test
	@mkdir -p $(COVERAGE_DIR)
	gcovr -r . --object-directory $(BUILD)/test \
	      --filter '(common|hal|app|services|drivers|bench)/' \
	      --html-details $(COVERAGE_DIR)/index.html --print-summary
	# Gate: at least 90 % of the lines of app/ and services/ (REQ-NFR-004).
	gcovr -r . --object-directory $(BUILD)/test \
	      --filter '(app|services)/' --fail-under-line 90 --print-summary

# Cross-compile the firmware for the ATmega328P.
$(AVR_ELF): $(AVR_SRCS) $(LIB_HDRS)
	@mkdir -p $(dir $@)
	$(AVR_CC) $(AVR_FLAGS) $(filter %.c,$^) -o $@

$(AVR_HEX): $(AVR_ELF)
	avr-objcopy -O ihex -R .eeprom $< $@

avr: $(AVR_HEX)

# Simulation build for the bench (REQ-FUN-006): the MQ-5 channel reads the potentiometer on A2.
# @req REQ-FUN-006
avr-sim:
	@mkdir -p $(BUILD)/avr-sim
	$(AVR_CC) $(AVR_FLAGS) -DGG_SIM_POT $(AVR_SRCS) -o $(BUILD)/avr-sim/gasguard_sim.elf
	avr-objcopy -O ihex -R .eeprom $(BUILD)/avr-sim/gasguard_sim.elf $(BUILD)/avr-sim/gasguard_sim.hex

# RECAL bench build: the default MQ-5 zero is 135 raw instead of 111, so ZERO_LOW and RECAL
# show on the board after 1 h of clean air (REQ-FUN-007, REQ-HMI-011). Bench only (FMEA F49).
avr-recal:
	@mkdir -p $(BUILD)/avr-recal
	$(AVR_CC) $(AVR_FLAGS) -DGG_RECAL_TEST $(AVR_SRCS) -o $(BUILD)/avr-recal/gasguard_recal.elf
	avr-objcopy -O ihex -R .eeprom $(BUILD)/avr-recal/gasguard_recal.elf $(BUILD)/avr-recal/gasguard_recal.hex

# Bench build (FMEA F49): timing and stack statistics on the UART, and faults injected on
# purpose (`#h` watchdog hang, `#o` one overrun, `#f` three overruns). Never flashed on a unit in service.
# It measures REQ-SAF-005, REQ-SAF-008 and REQ-SAF-009 on the board; it implements none of them.
avr-bench:
	@mkdir -p $(BUILD)/avr-bench
	$(AVR_CC) $(AVR_FLAGS) -DGG_BENCH $(AVR_SRCS) bench/bench.c -o $(BUILD)/avr-bench/gasguard_bench.elf
	avr-objcopy -O ihex -R .eeprom $(BUILD)/avr-bench/gasguard_bench.elf $(BUILD)/avr-bench/gasguard_bench.hex

# Host run of the firmware tests built for the simulation (REQ-FUN-006).
# @verifies REQ-FUN-006
sim-test:
	@mkdir -p $(BUILD)/sim
	@rm -f $(BUILD)/sim/*.gcda # stale coverage counters from older runs
	$(CC) $(HOST_CFLAGS) -DGG_SIM_POT $(TEST_DIR)/app/firmware/test_firmware.c $(LIB_SRCS) $(UNITY_SRCS) -o $(BUILD)/sim/test_firmware
	./$(BUILD)/sim/test_firmware

# Memory budget check on the ELF file (REQ-NFR-005).
# @req REQ-NFR-005
# @verifies REQ-NFR-005
size: $(AVR_ELF)
	avr-size --mcu=$(AVR_MCU) -C $(AVR_ELF)
	avr-size --format=berkeley $(AVR_ELF) | \
	    awk -v flash_max=$(FLASH_BUDGET) -v ram_max=$(RAM_BUDGET) -f tools/size_check.awk

# Requirement traceability: fails on any requirement without code or test.
# TRACE_FLAGS is empty by default; pass --allow-gaps only for a work-in-progress check.
TRACE_FLAGS ?=
trace:
	$(PYTHON) tools/trace.py $(TRACE_FLAGS)

check: test lint coverage avr avr-sim avr-bench avr-recal size trace

# Mutation testing with Mull (docs/05-verification-plan.md §5). Not part of `make check`:
# it takes several minutes. `make mutation MODULES=app/detector` runs one module.
mutation:
	bash tools/mutation.sh $(MODULES)

clean:
	rm -rf $(BUILD)
