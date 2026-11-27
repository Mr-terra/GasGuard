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

`app/firmware` is not in the first run: its test binary runs for minutes
(scenarios over hours of simulated time), so each of its mutants is slow. It
comes once the timeout per mutant is tuned.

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
| `app/detector` | `detector.c:150`, `:248` | a `bool` set to `false` replaced by `42` | Equivalent | Mull artefact (see `diag.c`) |
| `app/detector` | `detector.c:151`, `:165`, `:297` | one `reset_counters()` call removed | Equivalent | The counters are cleared at init, by every WARMUP sample and at the end of the warm-up: any one of these calls alone leaves them at 0 on the way to NORMAL |
| `services/diag` | `diag.c:118`, `:134` | window maximum set to 42 | Killed | `diag_sensor_stuck_near_zero_is_caught_after_ten_minutes`: a stuck value under 42 looked like a moving one |
| `services/diag` | `diag.c:130` | window restart removed after a move | Killed | `diag_value_frozen_after_a_move_is_stuck_ten_minutes_after_the_move`: without it a sensor that moved once was never stuck again |
| `services/diag` | `diag.c:147` | `raw > 1023` into `>=` | Killed | `diag_stuck_check_accepts_the_full_adc_scale` |
| `services/diag` | `diag.c:42`, `:46`, `:47`, `:92`, `:131` | a `bool` set to `false` replaced by `42` | Equivalent | Mull artefact: 42 stored in a `bool` (LLVM `i1`) keeps its lowest bit, 0, so the value is still `false` |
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
| `app/channel_select` | `channel_select.c:28` | `any` initialised to 42 | Equivalent | Mull artefact (a `bool`) |
| `app/channel_select` | `channel_select.c:37` | `>` into `>=` | Equivalent | An equal value replaces the maximum by the same value |
| `services/calib` | `calib.c:71` | `raw > 1023` into `>=` in the temperature correction | Killed | `calib_temperature_correction_accepts_the_full_scale_raw` |
| `services/calib` | `calib.c:50`, `:55`, `:79`, `:82` | a limit moved by one (zero, saturation, clamps) | Equivalent | At the equal value both branches give the same result: 0 above the zero is 0, and a clamp to a value it already has changes nothing |

After triage:
- `services/diag`: 83 % (4 of the 20 survivors killed, the other 16 equivalent).
- `app/detector`: 92 % (4 of the 16 survivors killed, the other 12 equivalent).
- `services/filter`: 81 % (all 13 survivors equivalent).
- `app/channel_select`: 90 % (1 of the 3 survivors killed, the other 2 equivalent).
- `services/calib`: 91 % (1 of the 5 survivors killed, the other 4 equivalent).

The other survivors are still to triage (status on 2026-11-27).
