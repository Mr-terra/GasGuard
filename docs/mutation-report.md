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

The other survivors are still to triage (status on 2026-11-27).
