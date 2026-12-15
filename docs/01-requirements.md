# GasGuard — Software Requirements Specification

| Field | Value |
|---|---|
| Product | GasGuard — combustible gas detector firmware (portfolio / demonstrator) |
| Target | Arduino Uno R3 (ATmega328P, 16 MHz, 32 KB flash, 2 KB SRAM, 1 KB EEPROM) |
| Language | C99, bare-metal (avr-gcc + avr-libc, no Arduino framework) |
| Status | Implemented in v1.3; changes are approved by the author and dated in the text |

> **Disclaimer.** GasGuard is a learning and demonstration project. MQ-series
> sensors are uncalibrated, low-cost parts. This device is **not** a certified
> safety product and must never be used to protect people or property.

## 1. Purpose

GasGuard monitors combustible gas concentration with two semiconductor sensors,
raises a two-level alarm, drives an alarm relay output, and detects its own
faults. The design goal is **fail-safe behaviour**: when the device cannot trust
its own measurement, it must say so and move to a safe state.

## 2. Conventions

- Each requirement has a unique ID: `REQ-<AREA>-<NNN>`.
  Areas: `FUN` (function), `ALM` (alarm), `SAF` (safety / diagnostics),
  `HMI` (user interface), `CFG` (configuration / storage), `LOG` (event log),
  `CAL` (zero calibration), `NFR` (non-functional).
- "shall" = mandatory, "should" = recommended.
- Every requirement must be traced to code (`@req` tag) and to at least one test
  (see `docs/05-verification-plan.md`).
- Concentrations are expressed in **%LEL** (percent of the Lower Explosive
  Limit), the reference unit of industrial gas detectors. Conversion from raw
  sensor value is an approximation (see REQ-FUN-003).

## 3. Operating modes

`WARMUP → NORMAL ⇄ ALARM_1 → ALARM_2 (latched)`, after a boot sequence (INIT:
relay low, reset cause logged, configuration loaded; SELF_TEST: channels, stack
and start counter initialised; a failed boot resets the board through the
watchdog).
Any mode → `FAULT`. `NORMAL` ⇄ `MAINTENANCE` (operator request, time-limited).

## 4. Functional requirements

| ID | Requirement |
|---|---|
| REQ-FUN-001 | The firmware shall sample each gas sensor channel (MQ5 on A0, MQ2 on A1) every 100 ms. |
| REQ-FUN-002 | The firmware shall filter each channel with the median of its last 3 raw samples, followed by a moving average over the last 8 medians. |
| REQ-FUN-003 | The firmware shall convert the filtered value to %LEL using a per-channel linear calibration: the zero offset stored in configuration, the span compiled in. *Decided by the author on 2026-11-29 for the bench hardware; to re-evaluate if the sensors or the MCU change (docs/02, ADR-10): no reference gas on the bench. A product calibrates the span with a certified reference gas at commissioning and at each periodic gas test.* |
| REQ-FUN-004 | The firmware should apply a linear temperature compensation using the temperature sensor on A3, only when that sensor is valid: the read worked and the reading is between 0 and 50 °C. An unplugged sensor shall read as not valid. |
| REQ-FUN-005 | The reported concentration shall be the **maximum** of the valid gas channels (conservative choice). |
| REQ-FUN-006 | In simulation build mode, the potentiometer on A2 shall replace the MQ5 channel, so the full logic can be exercised without gas. |
| REQ-FUN-007 | When the filtered raw value of a gas channel stays more than 5 LSB (0.5 %LEL) below its zero offset for 1 hour, the firmware shall log a `ZERO_LOW` event (channel and lowest raw value), once per channel per boot. |

## 5. Alarm requirements

| ID | Requirement |
|---|---|
| REQ-ALM-001 | The firmware shall enter ALARM_1 when the concentration is ≥ AL1 threshold (default 10 %LEL) for 3 consecutive filtered samples. |
| REQ-ALM-002 | The firmware shall enter ALARM_2 when the concentration is ≥ AL2 threshold (default 25 %LEL) for 3 consecutive filtered samples. |
| REQ-ALM-003 | ALARM_1 shall clear automatically when the concentration falls below AL1 − hysteresis (default 2 %LEL) for 10 consecutive samples. |
| REQ-ALM-004 | ALARM_2 shall be **latched**: it shall only clear on an operator reset, and only if the concentration is below AL1 − hysteresis. |
| REQ-ALM-005 | Threshold configuration shall be rejected unless 0 < AL1 < AL2 ≤ 60 %LEL and 0 ≤ hysteresis < AL1. |
| REQ-ALM-006 | Alarm detection shall be inhibited during WARMUP; the inhibition shall be visible on the display. |
| REQ-ALM-007 | If the concentration is ≥ AL1 and < AL2 at the end of the warm-up period, the warm-up shall be extended once by 60 s, with alarms still inhibited and the extension shown on the display. The warm-up shall end as soon as the concentration falls below AL1 or reaches AL2 during the extension, and at the latest when the 60 s are over; alarm detection then applies normally (REQ-ALM-001, REQ-ALM-002). At or above AL2 at the end of the warm-up, the warm-up shall not be extended. |

## 6. Safety and diagnostic requirements

| ID | Requirement |
|---|---|
| REQ-SAF-001 | The alarm relay shall be **energised in the healthy, no-alarm state** and de-energised in ALARM_2, FAULT, and on power loss (fail-safe / normally-energised output). |
| REQ-SAF-002 | A gas channel shall be declared faulty if its raw ADC value is ≤ 5 (open circuit / missing sensor) or ≥ 1018 (short circuit), or if its ADC read fails, for 5 consecutive samples. These three causes count together. It shall return to service after 600 consecutive valid samples (60 s). |
| REQ-SAF-003 | A gas channel shall be declared faulty if its raw value does not change by more than 1 LSB over 10 minutes outside WARMUP (stuck sensor). It shall return to service as soon as its value moves by more than 1 LSB. |
| REQ-SAF-004 | The firmware shall measure the internal 1.1 V bandgap through the ADC 2 s after start-up, then every 60 s. A failed or out-of-tolerance (±10 %) measurement shall be measured again 1 s later; an ADC fault shall be raised only if both measurements fail or are out of tolerance. After each reset, the first failed or out-of-tolerance measurement shall be written to the event log with its raw value (0 if the read failed), even if the second one is good. |
| REQ-SAF-005 | The hardware watchdog shall be enabled with a timeout of 500 ms and serviced only from the main loop once all periodic tasks have run. |
| REQ-SAF-006 | At boot, the firmware shall read the reset cause and write it to the event log, with its own code for a watchdog and for a brown-out reset. *Display of the cause removed, approved by the author on 2026-12-15: it was never implemented, and the bootloader of the board clears the cause (README, known limitations).* |
| REQ-SAF-007 | If all gas channels are faulty, or the ADC is faulty, the firmware shall enter FAULT. FAULT shall de-energise the relay and sound the fault buzzer pattern. FAULT shall be latched until a restart, except when every channel is out only because it is stuck (REQ-SAF-003): that FAULT shall end by itself as soon as a channel is in use again, and the detector shall return to the state it had before. |
| REQ-SAF-008 | The scheduler shall detect a task overrun (cycle > 100 ms) and log it; 3 consecutive overruns shall raise FAULT. |
| REQ-SAF-009 | Unused stack shall be painted at boot; the firmware shall check the stack watermark every second and raise FAULT if fewer than 64 bytes remain. |
| REQ-SAF-010 | The firmware shall not use dynamic memory allocation or recursion. |
| REQ-SAF-011 | If the firmware starts 3 times in a row without having run 60 s after the end of the warm-up period, it shall enter FAULT at the next start and at every following start, and log this fault at each of them, as well as the reset and the configuration source. The count shall be cleared 60 s after the end of the warm-up period. |

## 7. User interface requirements

| ID | Requirement |
|---|---|
| REQ-HMI-001 | The LCD shall show the mode on line 1 and the concentration (%LEL) on line 2, refreshed at least every 500 ms. |
| REQ-HMI-002 | The LCD backlight colour shall be green (NORMAL), yellow (ALARM_1, WARMUP, MAINTENANCE), red (ALARM_2), and blinking amber (FAULT). |
| REQ-HMI-003 | The buzzer shall use distinct patterns: ALARM_1 = slow beep (1 Hz), ALARM_2 = fast beep (4 Hz), FAULT = 1 beep every 5 s. |
| REQ-HMI-004 | A short press (< 1 s) on the button shall acknowledge (silence) the buzzer for ALARM_1. For ALARM_2, a short press shall silence the buzzer for at most 60 s in total per ALARM_2 episode: once 60 s of silence have been used, further short presses shall have no effect until the alarm is reset or the state changes (a passage through FAULT included). |
| REQ-HMI-005 | A long press (≥ 3 s) on the button shall request ALARM_2 reset (see REQ-ALM-004). |
| REQ-HMI-006 | A press on the button in NORMAL for ≥ 3 s shall run a **functional test**: buzzer, all backlight colours, relay toggle, then return to NORMAL. |
| REQ-HMI-007 | All button inputs shall be debounced (stable for 30 ms). |

## 8. Maintenance mode

| ID | Requirement |
|---|---|
| REQ-HMI-008 | A touch on the touch sensor for ≥ 3 s in NORMAL shall enter MAINTENANCE, unless the concentration is at or above the ALARM_1 clear level (AL1 − hysteresis, 8.0 %LEL with the defaults): the request shall then be ignored. |
| REQ-HMI-009 | In MAINTENANCE, the relay shall hold its last healthy state, alarms shall be shown but not output, and "MAINT" shall be displayed permanently. |
| REQ-HMI-010 | MAINTENANCE shall end automatically after 10 minutes (no forgotten inhibition). |
| REQ-HMI-011 | After a `ZERO_LOW` event, the LCD shall show `RECAL` on line 1 next to `NORMAL` until a calibration is accepted. The indicator shall not change the backlight colour or the buzzer, and shall not be shown in ALARM_1, ALARM_2 or FAULT. `RECAL` is not stored: after a reset it comes back once the condition of REQ-FUN-007 is met again. |

## 9. Configuration and storage

| ID | Requirement |
|---|---|
| REQ-CFG-001 | Configuration (thresholds, hysteresis, calibration, warm-up time) shall be stored in EEPROM in two copies (A and B), each protected by a CRC-16/CCITT-FALSE. |
| REQ-CFG-002 | At boot, the firmware shall use the first valid copy, repair the other, and fall back to compiled-in safe defaults if both are invalid (and log it). |
| REQ-CFG-003 | Configuration shall be validated (ranges, REQ-ALM-005, the zero offset ceilings of REQ-CAL-004) before use and before storage. |
| REQ-CFG-004 | The default warm-up duration shall be 120 s (configurable 30–600 s). |

## 10. Event log

| ID | Requirement |
|---|---|
| REQ-LOG-001 | The firmware shall record mode transitions, faults, resets, configuration events, and at the end of MAINTENANCE the highest reading of each sensor during it (record of the periodic gas test), in a ring buffer of 110 entries in EEPROM (the largest that fits in the 1 KB EEPROM with the zero offsets in the configuration; 111 before Day 6, change approved by the author on 2026-11-29). |
| REQ-LOG-002 | Each entry shall contain an uptime timestamp (s), an event code, and a 16-bit argument, and shall be protected by a CRC-16. |
| REQ-LOG-003 | The firmware shall write the log only on events (never periodically), to limit EEPROM wear. |
| REQ-LOG-004 | The log shall be dumpable over UART (38400 baud, 8N1) on the command `log`. |
| REQ-LOG-005 | On the UART command `status`, the firmware shall answer one line with the detector state, the concentration in use, the last raw values of the gas channels and of the temperature input, and whether the temperature reading is valid. |
| REQ-LOG-006 | On the UART command `cfg`, the firmware shall answer one line with the configuration in use: AL1, AL2, hysteresis (0.1 %LEL), warm-up time (s), the zero offsets of the MQ-5 and of the MQ-2 (raw), and its source (copy A, copy B or defaults). *Zero offsets added on Day 6, approved by the author on 2026-11-30.* |

## 11. Non-functional requirements

| ID | Requirement |
|---|---|
| REQ-NFR-001 | Application logic shall not depend on AVR headers; it shall build and run on a PC for unit testing. |
| REQ-NFR-002 | The code shall comply with the project coding standard (MISRA C:2012 subset, `docs/04-coding-standard.md`); deviations shall be documented. |
| REQ-NFR-003 | The build shall be warning-free with `-Wall -Wextra -Werror` and the extra flags listed in the coding standard. |
| REQ-NFR-004 | Unit test line coverage of the `app/` and `services/` layers shall be ≥ 90 %. |
| REQ-NFR-005 | Flash usage shall stay ≤ 80 % and static RAM ≤ 60 % of the ATmega328P capacity. |

## 12. Zero calibration

The zero offsets are calibrated on the board, with no PC, in clean air. The
calibration only proposes new offsets: the operator accepts them at the end.

| ID | Requirement |
|---|---|
| REQ-CAL-001 | In NORMAL, holding the button and the touch sensor together for 5 s shall start a zero calibration, and the start shall be logged. The two presses shall start less than 1 s apart; an input already held longer when the other one is pressed (stuck) shall start nothing and block nothing. While both are held after such a start, neither the functional test (REQ-HMI-006) nor MAINTENANCE (REQ-HMI-008) shall start. |
| REQ-CAL-002 | During a calibration, which lasts 72 h, detection shall stay fully active with the stored offsets. Line 1 of the LCD shall show `CAL` and the hours left. The firmware shall keep the lowest filtered raw value of each channel. |
| REQ-CAL-003 | The calibration shall be cancelled, the stored offsets kept and the cancellation logged with its reason, on: ALARM_1, ALARM_2, a latched FAULT, MAINTENANCE, or a channel excluded for an open circuit, a short circuit or a read error. A reset ends it without storing anything. *A channel out only because it is stuck, and the FAULT whose only cause is stuck channels (REQ-SAF-007), do not cancel it: with the MQ sensors a frozen value is clean calm air, the case being measured. Decided by the author on 2026-11-29 for the bench hardware; to re-evaluate if the sensors or the MCU change (docs/02, ADR-9).* |
| REQ-CAL-004 | A new offset above the ceiling of its channel (MQ-5: 160 raw, MQ-2: 80 raw), or more than 30 raw away from the stored offset, shall be refused and logged; the stored offsets are kept. |
| REQ-CAL-005 | At the end of the 72 h, the LCD shall show the old and new offsets of both channels for 10 min, on line 1 in place of `NORMAL` (an exception to REQ-HMI-001). A long press (≥ 3 s) within that time shall store the new offsets in the configuration (REQ-CFG-001), log them and clear `RECAL`; this long press shall not run the functional test. With no long press, nothing is stored and the timeout is logged. |
