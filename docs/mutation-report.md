# Mutation testing report

How well the unit tests check the code they run, measured with Mull
(`make mutation`; method in [`05-verification-plan.md`](05-verification-plan.md) §5).
Each module is mutated against its own unit test only.

## 1. Baseline (2026-11-27, `main` at `d93c5eb`)

Mull 0.34.2, LLVM 14, all mutators (`cxx_all`). Line coverage of the same tests: 99.3 %.

| Module | Mutants | Killed | Survived | Score |
|---|---|---|---|---|
| `services/crc16` | 25 | 25 | 0 | 100 % |
| `services/eventlog` | 97 | 88 | 9 | 90 % |
| `app/detector` | 158 | 142 | 16 | 89 % |
| `services/calib` | 46 | 41 | 5 | 89 % |
| `services/config` | 98 | 86 | 12 | 87 % |
| `app/channel_select` | 20 | 17 | 3 | 85 % |
| `app/hmi` | 140 | 119 | 21 | 85 % |
| `services/scheduler` | 79 | 67 | 12 | 84 % |
| `services/filter` | 69 | 56 | 13 | 81 % |
| `services/diag` | 99 | 79 | 20 | 79 % |
| **Total** | **831** | **720** | **111** | **87 %** |

`app/firmware` was not in the first run, on the idea that its test was too slow
for one run per mutant. Measured, it runs in about 1.3 s once instrumented (the
minutes were the `make test` build, with AddressSanitizer and coverage). It is
in the second run below.

## 1b. Second run: firmware, timeout and sanitizer (2026-11-27)

Two changes to `tools/mutation.sh` (see [`05-verification-plan.md`](05-verification-plan.md) §5):

- **Timeout per mutant** from the module's own run: 20 times the run without
  mutants, 1 s at least. `app/firmware` gets about 26 s, the other modules 1 s.
- **`-fsanitize=bool,enum`**, stopping at the first error. Without it, a mutant
  that leaves a `bool` uninitialised, or sets it to 42, was read as `false` by
  LLVM (42 has its lowest bit at 0) and survived. With it, a test that reads
  such a value fails: the mutant is killed when the value is read, and survives
  only when the value is written again before any read (then it is equivalent).

The firmware tests also fill the firmware state with the byte `0xA5` before each
boot: `firmware_boot()` must set every field it reads later. All tests passed
with it, under AddressSanitizer and UndefinedBehaviorSanitizer.

## 2. What survives

| Kind of mutant | Count | What it usually means |
|---|---|---|
| `cxx_assign_const`, `cxx_init_const` (a value replaced by 42) | 58 | A value written and then always overwritten, or a status initialised before every path sets it: often **equivalent**. Sometimes a field set at init that no test reads back: a **missing test** |
| `cxx_lt_to_le`, `cxx_gt_to_ge`, `cxx_le_to_lt`, `cxx_ge_to_gt`, `cxx_lt_to_ge`, `cxx_gt_to_le` (a comparison moved by one) | 37 | A **limit** that no test checks exactly on both sides: the main finding, since limits are one of the five test categories |
| `cxx_remove_void_call` (a call removed) | 7 | A call whose effect no test asserts (for example `reset_counters()`) |
| Arithmetic and other (`+` / `-`, `++` / `--`, `!=` / `==`) | 9 | To read one by one |

## 3. Triage

Each survivor is either killed by a new test, or recorded below as
**equivalent** (no behaviour can change) or **accepted** (with the reason).

| Module | Location | Mutant | Decision | Reason or test |
|---|---|---|---|---|
| `app/detector` | `detector.c:148`, `:323` | fault code at init, status of a NULL argument | Killed | `detector_fault_code_is_none_after_init_and_rejects_null` |
| `app/detector` | `detector.c:98` | counters not cleared when MAINTENANCE ends | Killed | `detector_gas_seen_in_maintenance_does_not_count_after_it`: gas seen in MAINTENANCE gave ALARM_1 one sample after it (REQ-HMI-009: alarms are not counted in MAINTENANCE) |
| `app/detector` | `detector.c:235` | counters not cleared when a stuck FAULT ends | Killed | `detector_samples_before_a_stuck_fault_do_not_count_after_it`: two samples before the FAULT and one after gave ALARM_1 |
| `app/detector` | `detector.c:48`, `:56`, `:64` | `< UINT8_MAX` into `<=` (counter saturation) | Equivalent | With `<=` a counter wraps from 255 to 0, but each counter is read only in the state where it stops at 3 or 10, and is cleared before it is read again: no state change can follow. The saturation stays as a defensive rule; a test of it would only pin an implementation detail |
| `app/detector` | `detector.c:127` | `al1 <= 0` into `al1 < 0` | Equivalent | `hysteresis >= 0` and `hysteresis < al1` already reject `al1 = 0`, so the first check never decides alone |
| `app/detector` | `detector.c:41` | `below_clear` set to 42 when the counters are cleared | Equivalent | `below_clear` is read only in ALARM_1, which is entered with gas at or above AL1, and that sample clears it |
| `app/detector` | `detector.c:123` | status initialised to 42 | Equivalent | Every branch sets the status before it is returned |
| `app/detector` | `detector.c:149` | `state_before_fault` set to 42 at init | Equivalent | Written again by every entry into FAULT before it is read |
| `app/detector` | `detector.c:248` | a `bool` set to `false` replaced by `42` | Killed | By the bool sanitizer (second run) |
| `app/detector` | `detector.c:150` | a `bool` set to `false` replaced by `42` | Equivalent | Written again before it is read |
| `app/detector` | `detector.c:151`, `:165`, `:297` | one `reset_counters()` call removed | Equivalent | The counters are cleared at init, by every WARMUP sample and at the end of the warm-up: any one of these calls alone leaves them at 0 on the way to NORMAL |
| `services/diag` | `diag.c:118`, `:134` | window maximum set to 42 | Killed | `diag_sensor_stuck_near_zero_is_caught_after_ten_minutes`: a stuck value under 42 looked like a moving one |
| `services/diag` | `diag.c:130` | window restart removed after a move | Killed | `diag_value_frozen_after_a_move_is_stuck_ten_minutes_after_the_move`: without it a sensor that moved once was never stuck again |
| `services/diag` | `diag.c:147` | `raw > 1023` into `>=` | Killed | `diag_stuck_check_accepts_the_full_adc_scale` |
| `services/diag` | `diag.c:42`, `:46`, `:47`, `:92`, `:131` | a `bool` set to `false` replaced by `42` | Killed | By the bool sanitizer (second run). In the first run they survived: 42 stored in a `bool` keeps its lowest bit, 0, and was read as `false` |
| `services/diag` | `diag.c:41`, `:43`, `:44`, `:45` | a field set to 42 at init | Equivalent | `range_ok_count` is cleared by the first bad sample before it is read; the window fields are rewritten by the first stuck sample, since `window_started` is false |
| `services/diag` | `diag.c:93` | `range_ok_count` set to 42 at recovery | Equivalent | Cleared by the next bad sample before it is read again |
| `services/diag` | `diag.c:62`, `:88` | saturation guard `<` into `<=` | Equivalent | The counter is only compared with `>=` to the same limit, and the recovery count is cleared when it reaches it: one more step is never seen |
| `services/diag` | `diag.c:124`, `:125` | `<` / `>` into `<=` / `>=` in the minimum and maximum | Equivalent | When the two values are equal, both branches give the same value |
| `services/diag` | `diag.c:193` | `delta < 0` into `<=` | Equivalent | `-0` is 0 |
| `services/diag` | `diag.c:197` | `<=` into `<` in the bandgap tolerance | Equivalent | `delta * 100` is a multiple of 100 and the limit is 2250, so equality never happens |
| `services/filter` | `filter.c:41` to `:45` | the clearing loops of `filter_init` changed (start, end, direction, value) | Equivalent | The sample and raw slots are only read once they have been written by a push: `count` and `raw_count` decide which slots are valid |
| `services/filter` | `filter.c:65`, `:77` | `<` / `>` into `<=` / `>=` in `min_u16` / `max_u16` | Equivalent | When the two values are equal, both branches give the same value |
| `services/filter` | `filter.c:135` | the ring index goes backwards (`+ 1` into `- 1`) | Equivalent | The ring is filled and emptied in the same order either way: the oldest slot is still the one overwritten, and the sum is the same |
| `app/channel_select` | `channel_select.c:36` | `i < count` into `<=` (one slot past the channels) | Killed | `channel_select_reads_only_the_channels_counted` |
| `app/channel_select` | `channel_select.c:28` | `any` initialised to 42 | Killed | By the bool sanitizer (second run) |
| `app/channel_select` | `channel_select.c:37` | `>` into `>=` | Equivalent | An equal value replaces the maximum by the same value |
| `services/calib` | `calib.c:71` | `raw > 1023` into `>=` in the temperature correction | Killed | `calib_temperature_correction_accepts_the_full_scale_raw` |
| `services/calib` | `calib.c:50`, `:55`, `:79`, `:82` | a limit moved by one (zero, saturation, clamps) | Equivalent | At the equal value both branches give the same result: 0 above the zero is 0, and a clamp to a value it already has changes nothing |
| `app/hmi` | `hmi.c:215`, `:224`, `:227`, `:228` | a backlight level of the functional test set to 42 | Killed | `hmi_functional_test_shows_red_green_blue_yellow_then_off`: the blue and yellow steps, and the channels that must stay off, were not checked |
| `app/hmi` | `hmi.c:144` | `now - since` into `now + since` in the long press | Killed | `hmi_long_press_is_timed_from_its_own_start`: every long-press test started at 0 ms, where the two are equal |
| `app/hmi` | `hmi.c:283` | `<` into `<=` when the unit is copied (one byte written past the text) | Killed | `hmi_format_lel_writes_nothing_after_its_terminator` |
| `app/hmi` | `hmi.c:76` | period of an unknown state set to 42 | Killed | `hmi_unknown_state_sounds_the_buzzer_continuously`: the fail-safe steady tone was not tested |
| `app/hmi` | `hmi.c:107`, `:118`, `:163`, `:202` | a `bool` set to `false` replaced by `42` | Killed | By the bool sanitizer (second run) |
| `app/hmi` | `hmi.c:108`, `:127` | a `bool` set to `false` replaced by `42` | Equivalent | Written again by `press_begin()` before it is read |
| `app/hmi` | `hmi.c:72` | period of the quiet states set to 42 | Equivalent | The beep length is 0: the buzzer is off for any period |
| `app/hmi` | `hmi.c:77` | beep length of an unknown state set to 42 | Equivalent | The period is 1 ms: a beep of 1 ms or more is a steady tone either way |
| `app/hmi` | `hmi.c:109`, `:164`, `:165` | a press or silence field set to 42 at init | Equivalent | Read only after `press_begin()` or `hmi_acknowledge()` has written it, since `held` and `active` start false |
| `app/hmi` | `hmi.c:261` | `tenth` initialised to 42 | Equivalent | Written before it is read |
| `app/hmi` | `hmi.c:272` | `n < 5` into `<=` in the digit loop | Equivalent | The largest value, 3276.7, has 4 integer digits: the loop ends on `whole == 0` first |
| `app/hmi` | `hmi.c:298` | `conc < 0` into `<=` | Equivalent | 0 is shown as 0 either way |
| `services/config` | `config.c:222` | repair of copy B removed | Killed | `config_load_uses_copy_a_and_repairs_copy_b` now reads copy B back: the test named the repair but did not check it |
| `services/config` | `config.c:72`, `:73` | sign conversion of a 16-bit field changed (`>` into `>=` or `<=`, `-=` into `+=`) | Equivalent | Each mutant adds or removes 65536 before the cast to `int16_t`, which GCC and Clang reduce modulo 65536: the same value comes out. The code avoids that implementation-defined cast; the mutants bring it back |
| `services/config` | `config.c:86`, `:87`, `:106`, `:167` | a CRC or status initialised to 42 | Equivalent | Written before it is read on every path; the CRC is not compared when its computation fails |
| `services/config` | `config.c:107` | a `bool` initialised to `false` replaced by `42` | Killed | By the bool sanitizer (second run) |
| `services/config` | `config.c:134` | `valid` initialised to 42 | Equivalent | Read only when the EEPROM read fails, which cannot happen for an address in range |
| `services/config` | `config.c:171` | `al1 <= 0` into `al1 < 0` | Equivalent | As in `detector.c:127`: `hysteresis >= 0` and `hysteresis < al1` already reject `al1 = 0` |
| `services/config` | `config.c:197` | `!=` into `==` before an empty branch | Equivalent | The branch does nothing: a failed repair is not fatal by design |
| `services/scheduler` | `scheduler.c:60` | init loop `i++` into `i--`, or `i < count` into `<=` | Killed | `scheduler_every_task_gets_its_own_period` (only task 0 was set) and `scheduler_with_eight_tasks_waits_for_all_eight_before_a_kick` (with eight tasks, `done[8]` overwrote `count`, and the watchdog was kicked with no task run) |
| `services/scheduler` | `scheduler.c:83` | `i < count` into `<=` at the cycle start | Killed | `scheduler_with_eight_tasks_waits_for_all_eight_before_a_kick`, same overwrite of `count` |
| `services/scheduler` | `scheduler.c:105`, `:107` | next due time from `now` instead of the last due time | Killed | `scheduler_task_a_little_late_keeps_its_rhythm`: a task checked 30 ms late drifted by 30 ms |
| `services/scheduler` | `scheduler.c:63`, `:84`, `:175` | a `bool` set to `false` replaced by `42` | Killed | By the bool sanitizer (second run) |
| `services/scheduler` | `scheduler.c:58` | cycle start set to 42 at init | Equivalent | `main.c` starts every cycle with `scheduler_begin_cycle()` before it ends one |
| `services/scheduler` | `scheduler.c:103`, `:107` | `< 2^31` into `<=` in the due test | Equivalent | Differs only for a gap of exactly 2^31 ms (24.8 days) between two calls; the scheduler runs every 100 ms |
| `services/scheduler` | `scheduler.c:148` | saturation guard `<` into `<=` | Equivalent | As in `diag.c:62`: the count is compared with `>=` to the same limit |
| `services/eventlog` | `eventlog.c:75`, `:108`, `:109`, `:122`, `:153`, `:191` | a CRC, status or head initialised to 42 | Equivalent | Written before it is read on every path |
| `services/eventlog` | `eventlog.c:76` | `intact` initialised to 42 | Equivalent | Written before it is read: the CRC computation fails only on a NULL pointer |
| `services/eventlog` | `eventlog.c:124` | `i < 4` into `<=` in the uptime loop | Equivalent | The fifth byte is the code byte, written by the next statement |
| `services/eventlog` | `eventlog.c:157` | `slot >= 111` into `>` | Equivalent | Slot 111 would start at address 1020 and end past the 1024-byte EEPROM: `hal_eeprom_read()` returns the same `GG_ERR_RANGE`. The check stays, so the service does not rely on the HAL bound |

| `app/firmware` | `firmware.c:269`, `:277`, `:498`, `:570`, `:669`, `:697`, `:842`, `:1029`, `:1093`, `:1152` | `now_ms / 1000` into `* 1000` in an event timestamp | Killed, except `:269`, `:277`, `:842` | No test checked the time of a log entry (REQ-LOG-002). The tests now check `uptime_s` of the mode change, overrun, bandgap, display, channel fault and peak entries, and `assert_uptimes_not_after()` checks every entry. The three boot entries are **equivalent**: `main.c` always boots at 0 ms, and 0 / 1000 = 0 * 1000 |
| `app/firmware` | `firmware.c:298` | hysteresis of the configuration replaced by 42 | Killed | `firmware_alarm_1_clears_with_the_hysteresis_of_the_configuration`: ALARM_1 holds at AL1 - hysteresis and clears one step below |
| `app/firmware` | `firmware.c:972`, `:1020`, `:1098` | the fault code of a stack, bandgap or timing fault replaced by 42 | Killed | The tests checked the FAULT state, not the code written to the log (`FAULT 4`, `FAULT 1`, `FAULT 3`) |
| `app/firmware` | `firmware.c:596`, `:1054`, `:1056` | `now - start` into `now + start` in the warm-up end and the start counter clear | Killed | `firmware_warmup_and_start_count_clear_hold_across_the_timer_wrap`: every test booted at 0 ms, where both are equal |
| `app/firmware` | `firmware.c:1060` | the complement byte of the cleared start counter wrong | Killed | Same test: it reads the two stored bytes, 0 and 0xFF |
| `app/firmware` | `firmware.c:224` | `raw <= 5` into `<` (open-circuit limit) | Killed | `firmware_reading_at_the_open_circuit_limit_is_never_used`: at exactly 5 the channel would be used for 5 samples before the range fault |
| `app/firmware` | `firmware.c:762` | end of the functional test `>=` into `>` | Killed | `firmware_functional_test_ends_exactly_six_seconds_after_it_starts` |
| `app/firmware` | `firmware.c:210`, `:331`, `:333`, `:334`, `:1116` | values of the `status` answer | Killed | No test checked the concentration in `status`, the raw value 0 after a failed read (REQ-LOG-005), or the zeros before the first sample |
| `app/firmware` | `firmware.c:1131`, `:1167`, `:1181`, `:1195` | value of a getter for a NULL pointer | Killed | `firmware_getters_give_the_safe_value_for_null`: FAULT, 0, false, false |
| `app/firmware` | `firmware.c:361` | peak at the start of MAINTENANCE set to 42 | Killed | `firmware_each_maintenance_starts_a_new_peak` now checks the MQ-5 peak of the second test is 0 |
| `app/firmware` | `firmware.c:392` to `:415` and others | an initialisation at boot skipped (a status check `==` into `!=`) or set to 42 | Killed | By the garbage fill before each boot and the bool sanitizer: a field read before it is set now fails the test |
| `app/firmware` | `firmware.c:153`, `:156`, `:182`, `:211`, `:212`, `:267`, `:268`, `:406`, `:411`, `:429`, `:430`, `:433`, `:488`, `:628`, `:691`, `:692`, `:788`, `:807`, `:813`, `:858`, `:897` to `:900`, `:928`, `:944`, `:968`, `:984`, `:1087`, `:1209` | a local or field initialised to 42 | Equivalent | Written before it is read on every path (30 mutants), or read only on a failure path that does not use it |
| `app/firmware` | `firmware.c:157`, `:336` | temperature or its reference replaced by 42 | Equivalent | The temperature coefficient is 0 until the sensors are characterised (known limitation): the correction adds nothing |
| `app/firmware` | `firmware.c:216`, `:247` | concentration of an invalid channel set to 42 | Equivalent | `channel_select_max()` never reads the value of an invalid channel |
| `app/firmware` | `firmware.c:329`, `:360`, `:377` | a loop over the channels `<` into `<=` | Equivalent | One write past the array, into the next field, which is written again before it is read: `button_db` and `temp_raw` by the rest of the boot, `maint_peak_logged[0]` (no peak can be waiting when a MAINTENANCE starts), `maint_peak_next` and `test_running` (set to 0, and cleared by `expire_test()` in the same step). A real overflow, but with no effect here; the loops keep `<` |
| `app/firmware` | `firmware.c:401` | silence not initialised at boot | Equivalent | The silence is read only in an alarm, and every change of state initialises it first |
| `app/firmware` | `firmware.c:407`, `:408`, `:409` | the peak copies at boot | Equivalent | Nothing is logged before a MAINTENANCE, and entering it clears the peaks |
| `app/firmware` | `firmware.c:533`, `:567`, `:568` | peak comparison `>` into `>=`, and the 409.5 %LEL clamp | Equivalent | An equal value gives the same peak; the highest reading is about 104 %LEL, so the clamp is never reached (kept as a guard for the 12-bit field) |
| `app/firmware` | `firmware.c:1135` | state on a `detector_state()` error replaced by 42 | Equivalent | `detector_state()` fails only on a NULL pointer, which a valid `fw` never gives |
| `app/firmware` | `firmware.c:227` | `now < warmup_end` into `<=` for the stuck diagnostic | Accepted | The sample at the exact end of the warm-up is counted as warm-up: the 10-minute stuck window starts 100 ms later. No safety effect; the warm-up end itself is tested at its limit |

| `app/cli` | `cli.c:205`, `:206`, `:416`, `:423` | the status of `cli_poll()` changed | Killed | `cli_poll_reports_ok_when_idle_and_over_unwritten_slots`: no test checked the status of a poll, idle or over the unwritten slots of the ring |
| `app/cli` | `cli.c:406` | `len < 16` into `<=` when a byte is stored | Killed | `cli_bytes_past_the_line_limit_never_run_a_command`: the 17th byte would overwrite `len`, so a stray 0xFF after 16 bytes set the length back to 0 and a `log` typed next ran |
| `app/cli` | `cli.c:57`, `:85` | output buffer and digit loop `<` into `<=` | Equivalent | The longest line is 45 bytes of 48 (35 of 40 before Day 6), and a 32-bit value has 10 digits: the loop ends on its other condition first |
| `app/cli` | `cli.c:97` | output length set to 42 after a flush | Equivalent | The output buffer is local and not used after its flush |
| `app/cli` | `cli.c:127` | code name lookup `<` into `<=` | Equivalent | `eventlog_read_slot()` returns only entries with a valid code, so the index is always in the table |
| `app/cli` | `cli.c:237` | `i < len` into `<=` when a line is compared | Equivalent | The last check `i == len` refuses a line of another length, whatever the stale byte after it |
| `app/cli` | `cli.c:252` | `value > 0` into `>=` | Equivalent | 0 prints as 0 either way |
| `app/cli` | `cli.c:353`, `:354` | dump position set to 42 at init | Equivalent | Set by `start_dump()` before a dump reads it |
| `app/firmware` | `firmware.c:816`, `:817` | the defaults set before the configuration is loaded | Equivalent | `config_load()` writes the configuration and its source before `cfg` can read them; the defaults only cover a boot that fails earlier |

After triage (twelve modules at the second run of 2026-11-27, fourteen since Day 6; the rows marked "Day 6" were measured again then):

| Module | Mutants | Score at baseline | Score now | Survivors left |
|---|---|---|---|---|
| `services/crc16` | 25 | 100 % | 100 % | 0 |
| `app/channel_select` | 20 | 85 % | 95 % | 1 equivalent |
| `app/cli` | 199 (Day 6) | 93 % (first run) | 96 % | 8 equivalent |
| `services/zerocal` | 120 (Day 6) | 84 % (first run) | 96 % | 5 equivalent |
| `services/scheduler` | 79 | 84 % | 94 % | 4 equivalent |
| `app/detector` | 158 | 89 % | 93 % | 11 equivalent |
| `app/hmi` | 241 (Day 6) | 85 % | 93 % | 16 equivalent |
| `services/calib` | 46 | 89 % | 91 % | 4 equivalent |
| `app/firmware` | 716 (Day 6) | 79 % (first run) | 90 % | 66 equivalent, 2 accepted |
| `services/eventlog` | 97 | 90 % | 90 % | 9 equivalent |
| `services/config` | 111 (Day 6) | 87 % | 90 % | 10 equivalent |
| `services/diag` | 99 | 79 % | 88 % | 11 equivalent |
| `services/filter` | 69 | 81 % | 81 % | 13 equivalent |
| `services/zerowatch` | 32 (Day 6) | 90 % | 90 % | 3 equivalent |
| **Total** | **2012** | | **92 %** | **161 equivalent, 2 accepted** |

Every survivor left is equivalent or accepted with its reason. No code bug was
found. The triage added 23 tests to the pure-logic modules, and 8 tests plus
new assertions in 11 existing tests to `app/firmware` (log timestamps, fault
codes, the timer wrap, the open-circuit limit, the `status` answer). The scores stay below 100 % because of defensive
code the project keeps on purpose: initial values, saturation guards, and
checks that another check already makes redundant.

**Day 6, step 1 (2026-11-29): zero offsets in the configuration, log of 110
entries.** `make mutation MODULES="services/config services/eventlog app/firmware"`:
`services/config` 111 mutants, 10 survivors (90 %); `services/eventlog` 97, 9
(90 %); `app/firmware` 528, 50 (90 %). Every new mutant (the zero fields, their
ceilings in `zeros_valid()`, the zeros read at boot) is killed. The survivors
are the equivalents and the accepted one already recorded in §3, at line
numbers moved by the change (for example `config.c:192` `al1 <= 0` into `< 0`,
was `:171`). For `eventlog.c:157` (`slot >= 110` into `>`), slot 110 would now
start at address 1019 and end past the 1024-byte EEPROM: still equivalent.

**Day 6, `cfg` with the zero offsets (2026-11-30).** `app/cli` 195 mutants, 8
survivors (95 %); `app/firmware` 530, 50 (90 %). The new mutants (the two
fields printed, their init, their copy in `firmware_config()`) are killed; the
survivors are the recorded equivalents, `cli.c:357`, `:358` being the former
`:353`, `:354`.

**Day 6, `ZERO_LOW` and `RECAL` (2026-11-30).**
`make mutation MODULES="services/zerowatch app/hmi app/cli app/firmware"`:

| Module | Location | Mutant | Decision | Reason or test |
|---|---|---|---|---|
| `services/zerowatch` | `zerowatch.c:38`, `:39` | start time or lowest value set to 42 at init | Equivalent | Both are written when a run starts, before they are read |
| `services/zerowatch` | `zerowatch.c:78` | `filtered < lowest` into `<=` | Equivalent | An equal value leaves the same lowest value |
| `app/hmi` | `hmi.c:354`, `:360` | `len < 16` into `<=` in `row_copy()` | Equivalent | The longest first-row text is 13 characters (`WARMUP +1 MIN`): the loops end on the terminator first. The guard stays for a longer text later |
| `app/firmware` | `firmware.c:559` | uptime of the `ZERO_LOW` entry set to 42 | Killed | `firmware_mq5_under_its_zero_for_one_hour_logs_zero_low_once` now checks the stamp, 3721 s within 1 s; `assert_uptimes_not_after()` only bounds it from above |
| `app/firmware` | `firmware.c:335` | filtered value set to 42 at boot | Equivalent | Read by the zero watch only for a usable sample, whose in-range reading writes it first |
| `app/firmware` | `firmware.c:546`, `:547` | event flag or lowest value set to 42 | Equivalent | `zerowatch_step()` writes the flag on every call that succeeds; the lowest value is read only with the flag, and written then |

The other survivors are the equivalents recorded above, at line numbers moved
by the change (`hmi.c` by 2, `firmware.c` by about 5 to 60).

**Day 6, the calibration service (2026-12-10).**
`make mutation MODULES=services/zerocal`: 102 mutants and 16 survivors at the
first run (84 %); after the triage and the review fixes (samples stamped before
the start, the accept timed, the range check at start), 116 mutants and 4
survivors (96 %). Line numbers are those of the final code.

| Module | Location | Mutant | Decision | Reason or test |
|---|---|---|---|---|
| `services/zerocal` | `zerocal.c:66` to `:68` | init loop bounds, direction, or the offsets set to 42 | Killed | `zerocal_init_sets_every_offset_whatever_the_memory_held` fills the state with garbage, then checks both channels of the view |
| `services/zerocal` | `zerocal.c:95` | start loop bounds or direction | Killed | `zerocal_new_run_forgets_the_lowest_values_of_the_last_one`; the `<=` bound writes past the array, which the canary word after the state now catches in every test |
| `services/zerocal` | `zerocal.c:171` | sample loop `<` into `<=` | Killed | The test samples are filled with 0xFF first, so a read past the arrays finds a usable low value and writes the canary |
| `services/zerocal` | `zerocal.c:48`, `:167` | `elapsed < ZEROCAL_PAST_MS` into `<=` | Killed | `zerocal_sample_exactly_half_the_timer_range_after_the_start_is_taken_as_before_it` |
| `services/zerocal` | `zerocal.c:194` | channel of the result set to 42 | Killed | `zerocal_sample_stamped_before_the_start_is_ignored` checks the channel of a NONE step |
| `services/zerocal` | `zerocal.c:65` | start time set to 42 at init | Equivalent | Read only in RUNNING and DECISION, and written when either starts |
| `services/zerocal` | `zerocal.c:128` | `candidate > stored` into `>=` | Equivalent | Equal values give a distance of 0 either way |
| `services/zerocal` | `zerocal.c:172` | `filtered < lowest` into `<=` | Equivalent | An equal value leaves the same lowest value |
| `services/zerocal` | `zerocal.c:244` | `elapsed < 72 h` into `<=` | Equivalent | At exactly 72 h the time left is 0 ms, which rounds up to 0 hours either way |

**Day 6, the calibration in the firmware (2026-12-10).**
`make mutation MODULES="services/zerocal services/eventlog app/cli app/hmi app/firmware"`,
then `app/hmi` and `app/firmware` again after the tests added by the triage.
Final: `services/zerocal` 120 mutants, 5 survivors (96 %); `services/eventlog`
97, 9 (90 %); `app/cli` 199, 8 (96 %); `app/hmi` 241, 16 (93 %); `app/firmware`
716, 68 (90 %). The eventlog and cli survivors are the recorded equivalents
(`cli.c` lines moved by 1 to 25: `:58`, `:86`, `:98`, `:131`, `:259`, `:274`,
`:379`, `:380`). Line numbers below are those of the final code.

| Module | Location | Mutant | Decision | Reason or test |
|---|---|---|---|---|
| `app/hmi` | `hmi.c:211` | gap between the presses `+` into `-` | Killed | `hmi_combo_presses_999_ms_apart_pair_and_1000_ms_apart_do_not` now also starts with the touch and presses the button 500 ms later: `0 - 500` wraps and would refuse the pair |
| `app/firmware` | `firmware.c:703` | uptime of a `CAL` entry set to 42 | Killed | `firmware_both_inputs_held_5_s_in_normal_start_a_calibration` checks the stamp of `CAL 0 0` within 1 s |
| `app/firmware` | `firmware.c:803` | configuration source after a store set to 42 | Killed | `firmware_clean_72_h_and_a_long_press_store_the_new_offsets` checks that `cfg` reports copy A |
| `app/firmware` | `firmware.c:804` | channel loop after a store `++` into `--` (MQ-5 only) | Killed | Same test: the MQ-2 now reads 50 LSB over its new offset as 5.0 %LEL |
| `app/firmware` | `firmware.c:864` | `CAL_ZERO` loop `<` into `<=` (a third entry) | Killed | Same test: exactly 2 `CAL_ZERO` entries |
| `app/firmware` | `firmware.c:921` | `zerocal_init()` of a corrupted run removed | Killed | `firmware_corrupted_calibration_is_an_internal_fault_not_a_reset`: without it the FAULT cancels the run one sample later and logs `CAL 2 4` |
| `services/zerocal` | `zerocal.c:55` | `elapsed` initialised to 42 | Equivalent | Used only for a time before the start: 42 ms instead of 0 still reads as inside the run, before the 10 min, and 72 hours left |
| `app/hmi` | `hmi.c:180`, `:182` to `:185` | a gesture field set to 42 at init | Equivalent | The pair, its start and the press times are written by the step that makes a pair, before any read |
| `app/hmi` | `hmi.c:513` | `n < 5` into `<=` in `row_number()` | Equivalent | An offset has at most 4 digits (ceiling 160, raw at most 1023): the loop ends on `rest == 0` first |
| `app/firmware` | `firmware.c:697`, `:726` | queue bound `<` into `<=` | Equivalent | One event queues at most 3 entries and the queue empties at one per sample, so it never holds 4 (F58); the shift copies a slot past the count, never read |
| `app/firmware` | `firmware.c:798`, `:804` | channel loops `<` into `<=` at the store | Equivalent | One write past the arrays, as the boot loops recorded above: `config_store()` encodes the named fields only, and the calibration and zero watch written past the arrays land in the next fields of the state, written again before they are read. A mutant only: the code loops on `FIRMWARE_CHANNELS` |
| `app/firmware` | `firmware.c:749`, `:761`, `:762`, `:895`, `:1241`, `:1294`, `:1295` | a local set to 42 before the call that writes it | Equivalent | `detector_fault_code()`, `diag_is_faulty()`, `diag_stuck_only()`, `cal_cancel_cause()`, `maint_peak_log_next()` and `hmi_combo_step()` write them; they fail only on a NULL pointer |
| `app/firmware` | `firmware.c:1068` | time of the accepting long press set to 42 | Accepted | 42 reads as before the decision, so a long press made after the 10 min but before the sample that ends the decision (at most 100 ms on the board) would still store. The test harness samples every 60 s and cannot place a press in that window; the offsets stored are validated either way (F54, F57) |

The other survivors are the equivalents recorded above, at line numbers moved
by the change.

