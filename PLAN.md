# GasGuard — day-by-day plan (≈ 4 h/day)

Each day ends with: `make check` green (gaps allowed with `--allow-gaps` until
day 5), `trace-check` skill, one `explain-module` session (30–45 min), commit.

## Day 1 — Foundations (no hardware needed)
- [x] Toolchain in WSL2: `sudo apt install build-essential gcc-avr avr-libc binutils-avr cppcheck clang-tidy gcovr python3-pip && pip install lizard`
- [x] Makefile with targets `test coverage lint avr size trace check`
- [x] Add Unity (git submodule or vendored in `third_party/unity`)
- [x] `common/gg_types/gg_types.h` (`gg_status_t`, units), HAL interfaces in `hal/*.h`, host fakes
- [x] GitHub Actions CI running `make check` on every push to `main` (green on `main` after pinning the runner to Ubuntu 22.04)
- [x] **Learn:** compilation chain (preprocessor → compiler → linker), headers vs sources, `static`

## Day 2 — Core logic, host-tested
- [x] `services/filter` (moving average) — REQ-FUN-002
- [x] `services/calib` (raw → 0.1 %LEL fixed-point, temp compensation) — REQ-FUN-003/004
- [x] `services/diag` (range, stuck-at, bandgap) — REQ-SAF-002..004
- [x] `app/detector` state machine + alarm logic — REQ-ALM-*, REQ-FUN-005 (`app/channel_select` for FUN-005)
- [x] Scenario tests SC-01..SC-10, SC-13
- [x] **Learn:** `enum` + `switch` state machines, fixed-point maths, integer promotion

## Day 3 — Hardware layer (board arrived)
- [x] Board drivers `hal/<peripheral>/<peripheral>_avr.c`: timer tick 1 ms, ADC (+ bandgap), GPIO, UART, watchdog, reset cause, EEPROM, I2C (TWI)
- [x] Wire the MQ modules per `docs/02-architecture.md` §2.1 (pull-downs, white wire insulated): MQ-5 on A0 and MQ-2 on A1, each with its 100 kΩ pull-down; 9 V jack fitted (5.12 V with both heaters, Day 5)
- [x] I2C scan → confirm LCD RGB address: 0x3E and 0x62 answer (0x70 also answers, to be identified)
- [x] `drivers/`: lcd_rgb, buzzer, relay, button (debounce), with host tests
- [x] First flash: boot banner on UART, LCD shows "GasGuard" (green backlight)
- [ ] **Learn:** registers and bit masks, `volatile`, ISRs, atomic access (quiz on the timer and channel_select done; drivers pending)

## Day 4 — Integration and robustness
- [x] `main.c` scheduler, watchdog kick policy, overrun + stack watermark — REQ-SAF-005..009 (stack painting and check: measured on the board on 2026-11-29; a value after an alarm is still open)
- [x] `services/config` A/B + CRC-16, `services/eventlog` ring buffer, CLI `log` — REQ-CFG-*, REQ-LOG-* (`status` came later with REQ-LOG-005, `cfg` after v1.0 with REQ-LOG-006)
- [x] HMI: patterns, ack/reset, functional test, maintenance mode, LCD concentration — REQ-HMI-* (FMEA F36 accepted by the author)
- [x] Scenario tests SC-11, SC-12, SC-14, SC-16 (SC-15 in unit tests)
- [x] Bench test with potentiometer (simulation build), then real gas sensors: real sensors done on Day 5 (lighter gas, ALARM_1/ALARM_2, latch, silence, maintenance, functional test); simulation build flashed and validated on 2026-11-14 (test report)
- [ ] **Learn:** CRC, EEPROM wear, watchdog design, why fail-safe relay
- [~] **Remove DEV-05** (docs/04 §5): removed where `app/` or the tests call the function; kept on the prototypes that only `main.c` calls (cppcheck does not lint `main.c`)
- [x] **Replace the TODO in `app/detector/detector.c`** (`default` branch of `step_state`) with `diag_raise()`, once the event log exists

## Day 5 — Evidence and presentation
- [x] `make check` without `--allow-gaps`: 100 % traceability (45/45, strict run of `tools/trace.py`)
- [~] `misra-review` on the whole tree: cppcheck MISRA and clang-tidy pass on every library and test file; `main.c` is outside the cppcheck scope and was reviewed by hand only
- [~] Hardware test report `docs/test-report.md` + logic-analyzer screenshots: Day 5 board session recorded (alarms, latch, HMI, log, bandgap fix, calibration); since then the watchdog (570 ms) and the stack were measured on 2026-11-29; open: relay module (none fitted), stack and display time after an alarm. Screenshots: none so far, no logic analyser on the bench; one can be added if a timing check needs it
- [ ] README: photo, demo GIF/video, quality badges (needs the bench for the photo and demo; wiring section exists)
- [x] Short section "How this project was built with Claude Code" (the `.claude/` setup as quality system)
- [x] Tag `v1.0` (after the author validates Day 5): on `cc7e4f5`
- [ ] **Learn:** full `explain-module` pass on `detector` and `diag` — quiz on the whole design

## After v1.0 — bench feedback and test quality (2026-11-19 to 2026-11-27)
Work decided by the author after the tag, from the bench sessions and the test
review. Each item has its requirement, tests and documents.
- [x] Warm-up extended once by 60 s when the gas is between AL1 and AL2 at its end, shown as `WARMUP +1 MIN`; no extension at AL2 or above (REQ-ALM-007, FMEA F04, F51); bench cases A to D passed
- [x] Bandgap measured 2 s after the start and confirmed 1 s later: two bad values in a row are the fault (REQ-SAF-004, FMEA F43, F52); power-ons by the jack and by RESET passed
- [x] Simulation potentiometer: two 330 Ω resistors and its own zero and gain, so the end stops read 0 and 100 %LEL (`docs/07-hardware.md`); `make check` builds the simulation image too
- [x] Mutation testing with Mull (`make mutation`): twelve modules, timeout per mutant from the module's own run, bool and enum sanitizer; every survivor triaged in `docs/mutation-report.md` (91 % over 1548 mutants); run locally on each module changed, not in the CI
- [x] `cfg` command: the configuration in use and its source, read only (REQ-LOG-006)
- [x] INIT and SELF_TEST described as the boot sequence, not detector states (`docs/01` §3)
- [x] Bench: cold start with a cold MQ-5, bandgap on USB alone, brown-out fuse read (`#b`: 2.7 V, not 4.3 V), `cfg` on the board, one hour without overrun, forced overruns, watchdog timing (sessions A and B, 2026-11-29, `docs/test-report.md`)

## Day 6 — On-board calibration (decided by the author on 2026-11-17)
Calibrate the gas zero offsets on the board itself, with no PC, and warn when
they are out of date. Requirement texts approved by the author: REQ-FUN-007,
REQ-HMI-011; the calibration requirements are written from the design below and
shown to the author before the code.
- [x] Requirements in `docs/01`: REQ-FUN-007 (`ZERO_LOW` event: filtered raw more than 5 LSB under the zero for 1 h, once per channel per boot), REQ-HMI-011 (`RECAL` next to `NORMAL` on line 1, no backlight or buzzer change, hidden in ALARM_1, ALARM_2 and FAULT), and the calibration requirements
- [x] Calibration design: start with button + touch held together for 5 s in NORMAL; 72 h with detection fully active on the old offsets, `CAL` and the hours left on the LCD, lowest filtered raw kept per channel; cancelled (old offsets kept, logged) on ALARM, FAULT, MAINTENANCE, an invalid channel or a reset; at the end the LCD shows old and new offsets, stored only on a long press (≥ 3 s) within 10 min
- [x] Guards against calibrating a slow leak as clean air: ceiling per channel (MQ-5 160, MQ-2 80) and at most ±30 raw of change per calibration; a result outside is refused and logged
- [x] `services/config`: zero offsets stored in the A/B copies with their CRC (REQ-CFG-001, completes REQ-FUN-003); the compiled-in offsets (MQ-5 111, MQ-2 35) become the defaults; handling of the copies written by the older, shorter layout
- [x] Tests first: new unit and scenario tests for `ZERO_LOW`, `RECAL`, the calibration (start, cancel cases, guards, accept, timeout), and the update of the existing tests (config size and layout, LCD line 1, firmware zero offsets read from the configuration). Each feature covers five kinds of case:
  - positive: the expected action happens (raw 6 LSB under the zero for 1 h logs `ZERO_LOW`; a clean 72 h run with a long press stores the offsets)
  - negative: nothing happens when it must not (raw at the zero or above; no press at the end; gesture held in ALARM or MAINTENANCE)
  - false positive: a short dip, noise or a single sample under the zero does not log `ZERO_LOW`; a button press alone or a touch alone does not start a calibration; the 3 s touch still enters MAINTENANCE
  - false negative: a real case is not missed (a dip that returns at 59 min and drops again still reaches 1 h on the next run; a slow leak during the calibration is refused by the ceiling or the ±30 limit; `RECAL` comes back after a reset)
  - limits: exactly 5 and 6 LSB under the zero, 59 min 59 s and 1 h, 4.9 s and 5 s of gesture, 2.9 s and 3 s of long press, 9 min 59 s and 10 min of decision time, ceiling 160 / 161 and 80 / 81, change of 30 and 31 raw, offsets near 0 and near 1023
- [x] `safety-impact` (new FMEA rows: slow leak calibrated as clean air, wrong gesture, offsets lost in EEPROM), docs/02 state machine and LCD, docs/05, README, `test-report` bench steps
- [x] Bench: full 72 h calibration on the board, `RECAL` forced with a raised offset

## Version 2 (planned)
Modbus RTU over UART (industrial standard), MQ7 CO channel with heater cycling,
PC simulator with plots, low-power mode, HIL test with a second board.
- [ ] Brown-out at 4.3 V: write only the extended fuse (`efuse = 0xFC`) with an ISP programmer, read back with `#b` (`BENCH EFUSE 252 4300`); FMEA F13 then goes from 30 to 15 (HW-006, decided by the author on 2026-11-29)
- [ ] Reset cause in the log: Optiboot clears MCUSR, so every start reads `RESET 4`; write a bootloader that passes MCUSR in r2 (same ISP programmer) and read it in `hal/reset_cause/reset_cause_avr.c`, so watchdog and brown-out resets are logged (REQ-SAF-006, bench 2026-11-29)
- [ ] Option: check at boot that the brown-out level is 4.3 V and enter FAULT otherwise (REQ-SAF-012, text to write and approve; only after the fuse is written, or the board starts in FAULT)

---

## Day 1 kick-off prompt for Claude Code

> Read CLAUDE.md and all files in docs/. Then do Day 1 of PLAN.md.
> Start by proposing the directory tree and the Makefile design, wait for my
> approval, then implement. Use the `new-module` skill for each HAL interface.
> At the end run `make check` (traceability with --allow-gaps) and summarise.
