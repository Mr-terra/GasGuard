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
| `app/detector` | `detector.c:48`, `:56`, `:64` | `< UINT8_MAX` into `<=` (counter saturation) | Missing test, to do | No test runs a counter to 255: with `<=` it wraps to 0. Harmless with today's state machine, but the saturation is a stated design rule |
| `app/detector` | `detector.c:127` | `al1 <= 0` into `al1 < 0` | Equivalent | `hysteresis >= 0` and `hysteresis < al1` already reject `al1 = 0`, so the first check never decides alone |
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

After triage, `services/diag`: 83 % (4 of the 20 survivors killed, the other 16 equivalent).

The other survivors are still to triage (status on 2026-11-27).
