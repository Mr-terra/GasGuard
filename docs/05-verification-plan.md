# GasGuard — Verification Plan

## 1. Levels

| Level | Where | What | Tool |
|---|---|---|---|
| L1 Static | CI | Warnings, MISRA subset, complexity, AVR-header isolation | gcc, cppcheck, clang-tidy, lizard, grep |
| L2 Unit | CI (PC) | Each `services/` and `app/` module with host fakes | Unity, gcov |
| L3 Scenario | CI (PC) | Full detector fed with scripted ADC sequences (time-stepped simulation) | Unity + `hal/*/*_fake.c` |
| L4 Hardware | Bench | Real board, potentiometer, then real gas (butane from an unlit lighter) | Manual, multimeter, event log |

Mutation testing (§5) measures how well the L2 tests check the code they run.

## 2. Test naming and tracing

- Test function name: `test_<module>_<behaviour>()`.
- Each test carries a comment tag `/* @verifies REQ-XXX-NNN */`.
- `tools/trace.py` builds `docs/traceability.md` (REQ → code → tests) and fails
  CI if a requirement has no implementation or no test.
- Every requirement is tested in five categories: positive, negative, false
  positive, false negative and limits. `docs/test-matrix.md` names the tests
  of each category, or says why a category does not apply.

## 3. Mandatory scenario tests (L3)

**Status:** SC-01 to SC-10 and SC-13 are implemented in
`tests/scenarios/test_scenarios.c` (Day 2). Deviations from the table below, all deliberate:
- SC-01 starts in WARMUP: INIT and SELF_TEST are the boot sequence of
  `firmware_boot()`, not detector states (`docs/01` §3); the boot is tested in
  `tests/app/firmware/test_firmware.c` (reset cause, configuration source,
  start counter, failed boot).
- SC-11, SC-12, SC-14 and SC-16 are implemented on Day 4 in
  `tests/scenarios/test_scenarios_day4.c` (SC-16 with the real scheduler). SC-15 (bandgap) is
  unit-tested in `tests/services/diag/test_diag.c`.
- SC-17 (Day 6, zero calibration) is tested in `tests/app/firmware/test_firmware.c`
  with samples every 60 s, so the 72 h run fits in a host test; the run logic
  alone is unit-tested in `tests/services/zerocal/test_zerocal.c`, and the
  gesture and the display in `tests/app/hmi/test_hmi.c`.


| ID | Scenario | Expected |
|---|---|---|
| SC-01 | Boot, healthy sensors | Boot (INIT, SELF_TEST) → WARMUP → NORMAL after warm-up time |
| SC-02 | Gas ramp 0 → 30 %LEL | ALARM_1 at ≥ 10 % (3 samples), ALARM_2 at ≥ 25 % |
| SC-03 | Single spike 50 %LEL for 1 sample | No alarm |
| SC-04 | Oscillation 9–11 %LEL | ALARM_1 does not chatter |
| SC-05 | ALARM_2 then gas drops, no reset | Stays ALARM_2 |
| SC-06 | ALARM_2, gas gone, long press | NORMAL |
| SC-07 | ALARM_2, gas still present, long press | Stays ALARM_2 |
| SC-08 | MQ5 unplugged (raw 0) | Channel fault, MQ2 still used, no FAULT |
| SC-09 | Both sensors unplugged | FAULT, relay off |
| SC-10 | Sensor stuck 10 min | Channel fault |
| SC-10b | Both sensors stuck 10 min (calm air), then one moves | FAULT code 6, then back to the previous state without a restart (firmware tests in `tests/app/firmware`; the scenario harness does not run the firmware sampling) |
| SC-11 | Config A corrupted | Config B used, A repaired, event logged |
| SC-12 | Config A and B corrupted | Defaults used, event logged |
| SC-13 | Gas during warm-up | No alarm, "WARMUP" shown |
| SC-14 | Maintenance for 11 min | Auto-exit at 10 min |
| SC-15 | Bandgap out of range | FAULT |
| SC-16 | 3 consecutive task overruns | FAULT |
| SC-17 | Button + touch held 5 s in NORMAL, 72 h of clean air, long press in the 10 min decision | `CAL 0 0`, `NORMAL CAL 72H` counting down, `Z old>new`, offsets stored (`CAL_ZERO` ×2, `CAL 1 0`), no functional test; an alarm, MAINTENANCE, a FAULT or an open channel during the run cancels it (`CAL 2 <reason>`); a change of more than 30 raw is refused (`CAL 3 <channel>`); no long press gives `CAL 4 0` |

## 4. Hardware test procedure (L4) — summary

1. Flash, open UART at 38400 (the firmware prints nothing by itself). Send
   `log` and `cfg`: check the reset cause and the configuration source.
2. Functional test (long press in NORMAL): buzzer, colours, relay click.
3. Simulation build: turn potentiometer → check thresholds, hysteresis, latch.
4. Unplug each sensor cable → raw value ≈ 0 on UART (`status`) and a
   `CHANNEL` entry in the log (verifies HW-001); the display does not show a
   single channel fault. Check with a multimeter that the white
   Grove wires are not connected (HW-002).
5. Unplug both → FAULT, relay released (measure with multimeter / LED).
6. Real gas: briefly release butane from an **unlit** lighter near the sensor,
   in a ventilated room, far from any flame → ALARM_1/2.
7. Optional, if a logic analyser is added to the bench: capture the I2C frames to the LCD; screenshot in `docs/img/`.
8. Dump the log (`log` command) and attach it to the test report.
9. Zero calibration (REQ-CAL-001..005): in NORMAL, hold the push button and the
   touch sensor together for 5 s → `NORMAL CAL 72H`, `CAL 0 0` in the log. A
   short test: hold the touch 3 s (MAINTENANCE) → `CAL 2 5`. The full test
   leaves the detector 72 h in clean air, then a long press while
   `Z old>new` is shown → `CAL_ZERO` ×2 and `CAL 1 0`, and `cfg` shows the new
   offsets.

Results are recorded in `docs/test-report.md` (date, firmware hash, pass/fail per step).

## 5. Mutation testing

Line coverage says which lines the tests run, not whether they check what those
lines do. Mutation testing checks that: the tool changes the code one small step
at a time (a "mutant": `>=` into `>`, `&&` into `||`, a call removed, a constant
replaced) and runs the module's tests against each mutant. A mutant that makes a
test fail is **killed**; one that **survives** is a change no test notices.

- Tool: [Mull](https://github.com/mull-project/mull) 0.34.2 for LLVM 14 (the
  clang of Ubuntu 22.04), with all its mutators (`cxx_all`).
- Command: `make mutation` (the fourteen host-tested modules of
  `tools/mutation.sh`, `app/firmware` and `app/cli` included), or
  `make mutation MODULES=app/detector`. It runs in WSL, outside `make check`
  (about 7 minutes), and writes `build/mutation/summary.txt` and one
  `build/mutation/<module>/report.txt` per module.
- Timeout per mutant: a mutant can turn a loop into an endless one, so each
  run is stopped after a delay. The script measures the module's test without
  any mutant and sets the delay to 20 times that run, 1 s at least
  (`TIMEOUT_FACTOR`, `TIMEOUT_MIN_MS`): 1 s for the small modules, about 26 s
  for `app/firmware`, whose test runs about 1.3 s once instrumented. A mutant
  stopped by the delay counts as killed.
- Sanitizer: the mutation build uses `-fsanitize=bool,enum` and stops at the
  first error. A `bool` or an enum read with a value it cannot hold (a field
  that a mutant left uninitialised) fails the test, instead of reading
  leftover memory. The firmware tests also fill the firmware state with a
  garbage byte before each boot, so `firmware_boot()` must set every field
  it reads.
- Scope: the module's own unit test (`tests/<layer>/<module>/test_<module>.c`)
  against the module's own source. A mutant killed only by another module's
  test still counts as a survivor here: each module's tests must stand alone.
  The board drivers (`hal/*/*_avr.c`) are out of scope: they do not run on the PC.
- Triage of each survivor, in the same change set:
  1. **Missing test**: write the test that kills it (TDD: red, then it passes
     on the real code).
  2. **Equivalent mutant**: the change cannot alter any behaviour (for
     example a check made redundant by another one). Record it in
     [`mutation-report.md`](mutation-report.md) with the reason.
  3. **Accepted**: the behaviour is real but not worth a test (for example a
     value written and then overwritten). Record it with the reason, as for
     a deviation.
- Score: killed / total, per module. The baseline and the survivors are in
  [`mutation-report.md`](mutation-report.md).
- When: locally, on each module whose code changes (a feature, a fix or a
  refactor), before the commit; `CLAUDE.md` "Workflow for every change" step 6,
  and the end-of-day review lists the score of each module changed. Not in the
  CI, by decision of the author: mutation testing measures the tests, and its
  result changes only when a module or its tests change. Once a test kills a
  mutant, it stays in `make test`, which the CI runs on every push to `main`, so a
  regression is still caught there. Running Mull on unchanged code in the CI
  would cost about 7 minutes for the same result.
