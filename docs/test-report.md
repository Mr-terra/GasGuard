# Test report

Hardware test results, one section per bench session. Each entry gives the
date, the firmware (branch and commit), and the result of each step. Steps not
yet run are listed as open, so nothing is reported as passed by default.

## Open steps for the next bench session (Day 5 and after)

No result is recorded for these steps yet. The steps confirmed on the board
(button, touch, LCD, `log`, second sensor, stuck channel, bandgap check, the three
buzzer patterns) are in the sessions below and have left this list. Each one needs the board, the
multimeter or the serial monitor (tools in
[`07-hardware.md`](07-hardware.md)).

| Step | What to check | Requirement |
|---|---|---|
| Stack watermark | Bench image: last number of the `BENCH` line **after an alarm** (boot, one minute, `log` dump, MAINTENANCE, functional test, FAULT 3 and one hour done in session B: 1057 to 1058 bytes); must stay above 64 bytes. These values date from before Day 6, which added 188 bytes of static RAM: about 870 bytes are expected now (calculated, not measured: the author keeps the calculation). The bench image has 118 more bytes of static RAM (1037 against 919), so the product image has at least about 118 bytes more free stack than the value read (the bench calls also use some stack) | REQ-SAF-009 |
| Bandgap raw value | The check itself passed; still open: raw value of the bandgap against AVcc (expected near 0xED at 4.75 V) | REQ-SAF-004 |
| Display time | Bench image: third number of the `BENCH` line **after an alarm** (FAULT, MAINTENANCE and the functional test done in session B: 5 to 6 ms); must stay well under 100 ms. The second number is the longest whole cycle | REQ-SAF-008 |
| Brown-out at 4.3 V | Version 2, once an ISP programmer is available (HW-006): write only `efuse = 0xFC` (read the three fuses first), then `#b` in the bench image must read `BENCH EFUSE 252 4300`; a start on USB alone must not reach the display | HW-006, FMEA F13 |
| Relay pull-down | Only once a relay module is fitted (none on the bench): relay state at reset, with and without the proposed 10 kΩ pull-down | REQ-SAF-001, FMEA F21 |
| New zero calibration | The MQ-5 read 96 on 2026-12-15, under its zero of 106: run the 72 h calibration again when the value is steady, then check `cfg` | REQ-CAL-002, REQ-CAL-005 |
| Zero offsets re-check | Every month for the first three months, then at each periodic gas test: `tools/status-log.ps1` for one day in clean air; the lowest MQ-5 and MQ-2 raw values must stay at or above the offsets (106 and 30 since the calibration of 2026-12-14). A value under an offset means a leak reads low by the gap: run a new calibration (FMEA F45) | REQ-FUN-003 |

## Day 6 — zero calibration on the board (2026-12-10 to 2026-12-15)

Firmware: branch `day-6`, commit `c70a189`. RECAL image on 2026-12-10, then the
product image from 2026-12-10 22:40 to the end. The sensors had been unpowered
for 10 days before the session. Board in a living room with normal use (cooking
included), not in controlled clean air. The results come from the serial
captures (`log`, `cfg`, `status`) and from the LCD as read by the author.

| Step | Result | Requirement |
|---|---|---|
| `RECAL` (RECAL image, MQ-5 zero 135) | **Pass**: `MODE 1` at 120 s, `ZERO_LOW 0 99` at 3720 s, so exactly 1 h after the warm-up, and `NORMAL RECAL` on line 1. Channels found stuck in between did not restart the hour (ADR-12) | REQ-FUN-007, REQ-HMI-011 |
| Change of plan | The MQ-5 lowest value, 99, is 36 raw under the zero of the RECAL image: that calibration would have been refused (limit 30). The calibration was run in the product image instead (zeros 111 and 35), so a refusal was not tried on the board | REQ-CAL-004 |
| Product image, after 24 h | `ZERO_LOW 0 101` at 64979 s; `STATUS 1 0 104 30 435 1` (MQ-5 104, MQ-2 30) | REQ-FUN-007 |
| Gesture | **Pass**: `CAL 0 0` at 86266 s, `NORMAL CAL 72H` on line 1, no `MODE 5` (MAINTENANCE) logged | REQ-CAL-001, REQ-CAL-002 |
| 72 h run | **Pass**: decision at 345466 s, 259200 s after the start, exactly 72 h. At least 6 stuck-only FAULTs during the run (those still in the ring) did not cancel it | REQ-CAL-002, REQ-CAL-003 |
| Decision and store | **Pass**: `CAL_ZERO 0 106`, `CAL_ZERO 1 30`, line 1 `Z 111>106 35>30`; long press accepted 270 s later, `CAL 1 0`; `cfg` then reads `CFG 100 250 20 120 106 30 0` (new offsets, copy A); `RECAL` gone from line 1 | REQ-CAL-005, REQ-CFG-001 |
| Power cut | **Pass**: USB and supply removed, then back: `RESET 4`, `MODE 1` at 120 s, no `CONFIG 2` any more; `cfg` unchanged (`106 30 0`); `STATUS 1 13 120 34 433 1` | REQ-CFG-001, REQ-CAL-005 |
| Stuck-only FAULT | **Pass**: 18 `FAULT 6` between 62713 s and 85932 s, lasting 1 s to 1352 s, all ended without a restart. The relay output is low during each one: nuisance FAULTs (FMEA F46) | REQ-SAF-003, REQ-SAF-007 |
| Reading without gas | On 2026-12-14 the reading rose to about 5 %LEL in the closed room (building without gas supply) and fell to 2.3, then 1.7 %LEL after the window was opened. Probable cause: cross-sensitivity to the room air (FMEA F05); the source was not identified. No alarm | REQ-FUN-005 |
| Cancel by ALARM_1 | **Pass**: lighter gas on purpose 5 s after `CAL 0 0`: `MODE 2` and `CAL 2 2` at 190 s, `MODE 3` at 191 s, back to `MODE 1` at 218 s; `cfg` still `106 30 0` | REQ-CAL-003, REQ-ALM-001, REQ-ALM-002 |
| Cancel by a channel out | **Pass, not planned**: 10 s after `CAL 0 0`, `CHANNEL 1` and `CAL 2 9` at 947 s; the MQ-2 was back in service for 54 s only, so it was not stuck. Not unplugged on purpose: probably a loose MQ-2 cable (the author later found one unplugged), perhaps linked to the next row. `cfg` still `106 30 0`. The author then cut the power to start clean | REQ-CAL-003, REQ-SAF-002 |
| Sensors touching each other | **Bench incident** (2026-12-14): the two sensor modules were in contact and the reading rose to 97 %LEL without gas: `MODE 2` then `MODE 3` at 901 s, `MODE 1` at 920 s. A false alarm, on the safe side; the exact electrical path was not measured. The modules must be fixed apart | REQ-ALM-002 |
| Cancel by MAINTENANCE | **Pass**: `CAL 0 0` at 930 s, `MODE 5` and `CAL 2 5` at 939 s; `cfg` still `106 30 0` | REQ-CAL-003, REQ-HMI-008 |
| MQ-5 after the gas and the contact | Raw 89 a few minutes later, 96 after one night (2026-12-15), so 10 raw under its new zero: a leak reads about 1 %LEL low on that channel (FMEA F45, F53). The cause is not proven; 99 was already read on 2026-12-10, before the contact. A new calibration is to be run when the value is steady | REQ-FUN-003, REQ-FUN-007 |
| Gas test after the incident | **Pass**: lighter gas on the MQ-2, then on the MQ-5, in MAINTENANCE: `MODE 5` at 45339 s, `MODE 1` at 45939 s (10 min), `PEAK 0 874` and `PEAK 1 791`, no alarm state. Both sensors respond | REQ-LOG-001, REQ-HMI-008..010 |
| Stuck-only FAULT, second night | 21 `FAULT 6` between 20254 s and 45216 s, 7972 s in total, 32 % of the time, the longest 2952 s; all ended by themselves. Too many for real use (FMEA F46) | REQ-SAF-003, REQ-SAF-007 |

Not run on the board: a refused calibration, the timeout and a failed store (host
tests only).

## v1.1 bench, session B: bench image (2026-11-29)

Firmware: branch `day-5-bench-efuse` at `2011451`, bench image
(`gasguard_bench.hex`), then the product image flashed back. Commands sent
with `tools\bench.ps1`: the bench letters (`#b`, `#s`, `#o`, `#f`, `#h`)
without a line end, the CLI commands with one (`-Command ("log" + [char]10)`).
`BENCH` line: uptime in s, longest cycle in ms, longest display in ms, free
stack in bytes. No relay module is fitted: the relay output was not checked.
Results given by the author.

| Step | Result | Requirement |
|---|---|---|
| Brown-out level (`#b`) | **Measured, F13 wrong**: `BENCH EFUSE 253 2700`, extended fuse 0xFD, BODLEVEL 0b101, brown-out at 2.7 V typical (datasheet 2.5 to 2.9 V), the Uno default. FMEA F13 said 4.3 V. The low supply between 2.9 V and about 4.5 V is caught by the bandgap check, not by the brown-out (session A, USB alone) | FMEA F13, REQ-SAF-004 |
| Statistics after boot (`#s`) | **Pass**: `BENCH 66 18 5 1058` at 66 s | REQ-SAF-008, REQ-SAF-009 |
| MAINTENANCE, functional test, `log` dump | **Pass**: `BENCH 789 25 5 1058` after a MAINTENANCE (`MODE 5` at 169 s, `MODE 1` at 769 s, then `PEAK` entries) and a functional test; `BENCH 871 25 5 1058` after a `log` dump | REQ-SAF-008, REQ-SAF-009, REQ-HMI-006, REQ-HMI-009 |
| One hour untouched | **Pass**: `BENCH 3880 65 5 1057`, no `OVERRUN` entry over 3880 s. Longest cycle 65 ms, under 100 ms; free stack unchanged. Two all-stuck FAULTs, as F46 describes: `CHANNEL 0` at 1329 s (MQ-5 frozen 10 min), `CHANNEL 1` at 1590 s, `FAULT 6`, `RECOVERED 0` and `MODE 1` at 1591 s; again `CHANNEL 0` and `FAULT 6` at 2196 s, `RECOVERED 0` at 2197 s. Both FAULTs ended 1 s after they started: the change of backlight colour and the buzzer at the FAULT entry probably move the MQ-5 reading by more than 1 LSB through the 5 V rail, so the end of the FAULT does not prove that the sensor responds (FMEA F46) | REQ-SAF-003, REQ-SAF-007, REQ-SAF-008 |
| One forced overrun (`#o`) | **Pass**: one `OVERRUN 0` at 4070 s, no FAULT, the detector stays in NORMAL; `BENCH 4070 150 5 1057` (the stretched cycle, 150 ms) | REQ-SAF-008 |
| Three forced overruns (`#f`) | **Pass**: three `OVERRUN 0` at 4127 s, then `MODE 4` and `FAULT 3` at 4128 s; the display shows FAULT and stays in FAULT until a RESET; `BENCH 4140 151 6 1057` | REQ-SAF-008 |
| Watchdog timing (`#h`) | **Pass, at the top of the range**: `BENCH HANG` at 12 ms, `BENCH BOOT 102` at 684 ms: 684 − 12 − 102 = **570 ms**, against 500 ms ± 10 % plus less than 20 ms of latency (maximum 570 ms). The 128 kHz watchdog oscillator of the ATmega328P typically runs slow at 5 V, which fits a measured period above 500 ms. 70 ms more before a reset on a hang is small against the alarm confirmation (3 samples of 100 ms). Criterion kept (decision of the author, 2026-11-29): 500 ms ± 10 % plus less than 20 ms; 570 ms is the reference of this board, and a later session must read within 20 ms of it, or the drift is investigated. One measurement: a second `#h` during the warm-up would count as a failed start (REQ-SAF-011) | REQ-SAF-005 |
| Reset cause in the log | **Limit confirmed**: after the RESET button (`97 RESET 4`, `MODE 1` at 120 s) and the watchdog reset (`100 RESET 4`, `MODE 1` at 120 s), both read `RESET 4` (unknown), never `RESET 3` (watchdog): the Optiboot bootloader of the Uno clears MCUSR before the firmware starts, so the log cannot tell a watchdog reset from a button reset. Planned for version 2: an Optiboot version that passes MCUSR to the firmware in register r2, written with the same ISP programmer as HW-006, so `RESET 3` and `RESET 2` become visible. No `FAULT 5`: the two starts were 3 min apart, past the warm-up and 60 s of running | REQ-SAF-006, REQ-SAF-011 |
| Product image back | **Pass**: after `tools\flash.ps1`, `#s` gives no `BENCH` line and no answer (no line end, so no CLI command) | FMEA F49 |

## v1.1 bench, session A: product image (2026-11-29)

Firmware: `main` at `d99fd33`, product image (`gasguard.hex`). Commands sent
with `tools\bench.ps1 -Command "<command>`n"` (it flushes the stray byte of the
port first; `tools\monitor.ps1` only reads). Results given by the author.

| Step | Result | Requirement |
|---|---|---|
| `cfg` command | **Pass**: `CFG 100 250 20 120 2` (the defaults, as the `CONFIG 2` entries of the log); `cf` and `cfg2` answer `ERR`; `STATUS 0 3 2 38 421 1` with the MQ-5 unplugged (raw 2, under the open-circuit limit) and `CHANNEL 0` logged at boot | REQ-LOG-006, REQ-LOG-005 |
| Cold start, MQ-5 unplugged for more than 48 h | **First try invalid**: the MQ-5 VCC wire was still unplugged, so the readings (WARMUP 50.5 %LEL at 0 s, 9.8 %LEL at 115 s) came from the MQ-2, which had been off only a few minutes. **Second try (bench image, session B, MQ-5 VCC plugged, sensor cold): pass, extension not reached**: `STATUS 0 116 226 40 421 1` in the first 10 s (11.6 %LEL, MQ-5 raw 226), `STATUS 1 28 139 38 421 1` after the warm-up (2.8 %LEL); log `RESET 4`, `CONFIG 2`, `MODE 1` at 120 s, no `CHANNEL 0`. Below AL1 at the end of the warm-up, so no extension, as REQ-ALM-007 asks. On 2026-11-19, after 2 days unplugged, a sensor read 10.4 %LEL at 120 s; that reading may also have come from the MQ-2 and is not used as evidence. The case the extension covers (a reading at AL1 or above at the end of the warm-up, FMEA F04) The extension itself is shown with the potentiometer (2026-11-19, cases A to D) | REQ-ALM-006, REQ-ALM-007 |
| Start on USB alone | **Pass, safe side**: 4.49 V measured between the Arduino 5V and GND pins. Log: `MODE 4` and `FAULT 1` at **0 s**, `CHANNEL 0` at 0 s, then `BANDGAP 259` at 2 s. The FAULT comes from the gas channels before the bandgap check: no channel is valid while the supply rises (REQ-SAF-007); the bandgap is first measured at 2 s, as REQ-SAF-004 asks, and reads out of tolerance (259, about 4.34 V at that moment). Its confirmation 1 s later is not seen, the detector being in FAULT already. The FAULT stays latched after the jack is plugged; one RESET gives WARMUP | REQ-SAF-004, REQ-SAF-007, FMEA F43 |
| Brown-out level, by avrdude | **Not possible**: `avrdude -c arduino ... -U efuse:r:-:h` reads `0x0`. Optiboot does not read the fuses, so this is not the fuse value (with that bit at 0 it would wrongly decode as 4.3 V). Moved to the bench image, `#b` | FMEA F13 |

## Day 5 — buzzer, silence and bench supply (2026-11-27)

Firmware: `main` at `8e76327`, simulation image (`gasguard_sim.hex`, flashed
with `-Bench`), supply on the DC jack plus USB. Results given by the author.

| Step | Result | Requirement |
|---|---|---|
| ALARM_1 buzzer rate | Pass: potentiometer between 10 and 25 %LEL, ALARM 1, one beep per second | REQ-HMI-003 |
| ALARM_2 silence limit | Pass: 28.8 %LEL, ALARM 2; a short press silences the buzzer; a second short press at 30 s does not extend the silence; the buzzer sounds again 60 s after the first press | REQ-HMI-004 |
| ALARM_2 reset | Pass: back to 3.6 %LEL, long press of 3 s, NORMAL | REQ-ALM-004, REQ-HMI-005 |
| ALARM_1 silence | Observation: a short press in ALARM_1 silences the buzzer until the state changes; it never sounds again on its own. This is what REQ-HMI-004 asks (no time limit for ALARM_1); the relay stays released and the display shows ALARM 1. Kept as it is (decision of the author, 2026-12-15) | REQ-HMI-004 |
| Potentiometer at its end stops | **Bench set-up fault, fixed**: at the left end stop the potentiometer read 5 (the open-circuit limit), so the channel was left out (`CHANNEL 0`) and came back only after 60 s of valid readings (REQ-SAF-002, as designed). Two 330 Ω resistors in series with the module supply (section 1 of `07-hardware.md`) give 36 at the left end and 986 at the right end: 3.6 to 98.6 %LEL with the image of that day, no channel fault. The simulation build since 2026-11-27 (zero 36, gain 270/256) reads them as 0.0 and about 100 %LEL: **pass** on the board (2026-11-27, commit `2e6849f`), the reading follows the knob from one end stop to the other without a channel fault | REQ-SAF-002, FMEA F41 |
| Bandgap at power-up | Observation: `BANDGAP 266` then `FAULT 1` at 0 s on some starts made by plugging the jack or the USB (entries 45, 74, 79 of this session). A start made by the reset button with the supply stable gave no `BANDGAP` (entries 82 to 84), and the 5V pin read 5.12 V: the supply dips for a moment when it is plugged, and the check at 0 s sees it. Change of REQ-SAF-004 asked by the author (measure later, confirm with a second measurement) | REQ-SAF-004 |
| Power-on with the confirmed bandgap check | Pass with `2e6849f` (REQ-SAF-004 of 2026-11-27): several power-ons by plugging the jack, and a start by the reset button, gave no `FAULT 1`. The start on USB alone is still open | REQ-SAF-004, FMEA F43 |
| Start counter | Observation: every start counts, plugging and unplugging included (the bootloader clears the reset flags), so a series of rewirings gives `FAULT 5`, as FMEA F33 says. Bench habit: wire with the power off, power once, and let it run 3 min before a deliberate reset | REQ-SAF-011 |

## Day 5 — warm-up extension (2026-11-19)

Firmware: branch `day-5-warmup-extension`, commit `d457c98`, simulation image
(`gasguard_sim.hex`, flashed with `-Bench`): the potentiometer on A2 replaces
the MQ-5. Each case starts with a reset; the line 2 of the display gives the
%LEL used to set the potentiometer. Result given by the author.

| Case | What was done | Result | Requirement |
|---|---|---|---|
| A, gas falls below AL1 | About 15 %LEL during the warm-up, then below 10 %LEL during the extension | Pass: `WARMUP` (yellow), `WARMUP +1 MIN` at about 120 s, NORMAL (green) as soon as the reading fell below 10 %LEL | REQ-ALM-007, REQ-ALM-006 |
| B, gas stays between AL1 and AL2 | About 15 %LEL from the start, kept | Pass: `WARMUP +1 MIN` up to about 180 s, then ALARM 1 with its slow beep | REQ-ALM-007, REQ-ALM-001 |
| C, gas at AL2 or above at the end | Above 25 %LEL from the start | Pass: no `WARMUP +1 MIN`, ALARM 2 right after 120 s | REQ-ALM-007, REQ-ALM-002 |
| D, gas rises to AL2 during the extension | About 15 %LEL, then above 25 %LEL while `WARMUP +1 MIN` was shown | Pass: ALARM 2 at once, without waiting for the end of the minute | REQ-ALM-007, REQ-ALM-002 |
| Touch refused with gas | NORMAL, about 9 %LEL, touch held 3 s; then below 8.0 %LEL, touch held 3 s | Pass: no `MAINT` at about 9 %LEL, NORMAL kept; `MAINT` entered below 8.0 %LEL | REQ-HMI-008 |

The 60 s limit of the ALARM_2 silence (REQ-HMI-004) was not run in this session
(buzzer not connected); it passed on 2026-11-27.

## Day 5 — relay output D5 at reset (2026-11-17)

Firmware: `main` at `6debe95` (release v1.1). No relay module fitted (as in
[`07-hardware.md`](07-hardware.md)). Multimeter on 20 V DC: COM to an
Arduino GND pin, V to the Arduino D5 pin.

| Check | Result | Requirement |
|---|---|---|
| D5 in NORMAL | About 5 V: the relay output is driven high (healthy) | REQ-SAF-001 |
| D5 with RESET held | About 0.5 V: during reset the pin is an input and the MCU does not drive it high. The pin floats: the low reading comes partly from the 10 MΩ input of the multimeter. With a relay module, the pull-down HW-004 (FMEA F21) is still needed so that the driver input reads low | REQ-SAF-001, F21 |
| D5 after RESET is released | Back to about 5 V once the firmware starts (WARMUP) | REQ-SAF-001 |
| D5 in MAINTENANCE | About 5 V: the relay holds its last healthy state, as REQ-HMI-009 requires | REQ-HMI-009 |

## Day 5 — periodic gas test and UART input (2026-11-17)

Firmware: `main` at `6debe95` (release v1.1). Sensors in clean air before the
test; lighter gas (unlit lighter) on each sensor in MAINTENANCE.

| Check | Result | Requirement |
|---|---|---|
| Periodic gas test | **Pass**: `MODE 5` at 9294 s, `MODE 1` at 9894 s, exactly 10 minutes later, then `PEAK 0 676` (MQ-5, 67.6 %LEL) and `PEAK 1 784` (MQ-2, 78.4 %LEL), both above 100 (10 %LEL); no `OVERRUN`. During MAINTENANCE `STATUS 5 54 165 40 432 1`: the reading was shown, no alarm state was entered. The relay is not fitted and the buzzer was not plugged in, so "no relay drop and no buzzer" was not checked on the board (host tests cover it) | REQ-SAF-003, REQ-HMI-009, REQ-HMI-010, REQ-LOG-001 |
| Highest reading | About 80 %LEL at most, with the lighter held on the sensor. The module output cannot reach 5 V (the sensor resistance never falls to 0), so the reading tops out near raw 900, that is about 80 to 90 %LEL with the zero offsets. Far above AL2 (25 %LEL); the span is not checked with a reference gas | REQ-FUN-003 |
| UART input | **Pass**: `status` twice in one write (14 bytes): two `STATUS` lines. A 16-character line, then `status`: `ERR` then `STATUS`. An 18-character line, then `status`: `ERR` then `STATUS` (the line is cut at 16 characters, refused, and the parser is ready for the next line) | REQ-LOG-004, REQ-LOG-005 |
| Stuck-channel faults in clean air | Seen in the same log: one channel drops (`CHANNEL`) and, when the other one is also flat for 10 minutes, `FAULT 6`, cleared by itself (`RECOVERED`) seconds to minutes later. Since the flash of v1.1 (2.7 h): 4 `FAULT 6`, about one every 40 minutes; in the run before it (entries 102 to 62, the old offsets): one every 10 to 15 minutes. Behaviour as specified (REQ-SAF-003, REQ-SAF-007), but frequent in a still room: each one drops the relay. To review (proposal to the author) | REQ-SAF-003, REQ-SAF-007 |

## Day 5 — temperature coefficient and buffer (2026-11-15 to 2026-11-17)

Firmware: `day-5-temp` for the measurement, then `day-5-fix-temp-range` at
`2e8661a` (range 217 .. 769) for the buffer check. Sensors in clean air, board
powered all along. `tools/status-log.ps1` sent `status` every 5 minutes into
`status-log.csv` (not in the repository). Rows used: 2026-11-15 11:58 to
2026-11-17 11:30, 554 valid rows; earlier rows were left out (breath on the
sensors until 01:13, temperature sensor next to the board until 11:40). Gap from
15:03 to 16:35 on 2026-11-16 (PC away, board powered). 38 rows in FAULT (stuck
channel, cleared by itself).

| Check | Result | Requirement |
|---|---|---|
| Temperature swing | Raw 403 to 440, that is 16.3 to 19.3 degC (unheated living room). Wider swings were not possible in this room | REQ-FUN-004 |
| Slope, first day | MQ-5 +0.49 raw per temperature raw (r 0.58), MQ-2 +0.20 (r 0.52) | REQ-FUN-004 |
| Slope, second day | MQ-5 +0.39 (r 0.44), MQ-2 +0.23 (r 0.42) | REQ-FUN-004 |
| Other causes | Every evening the MQ readings rose while the temperature hardly moved: 3-hour means, MQ-5 116 at 15:00 then 127 at 18:00 for +0.2 degC on 2026-11-15, and 122 at 18:00 on 2026-11-16 (MQ-2 37.7 to 43.2, then 45.1). At the same temperature (raw about 419) the MQ-5 read 116 on 2026-11-15 at 15:00 and 112 on 2026-11-17 at 09:00, but at another time of day. Over whole days the baseline hardly moved: daily minimum 112 then 111, daily median 117 then 116. A straight-line fit against time inside one day gives about -0.3 raw per hour, but that slope comes from the evening rise, not from a drift. Activity in the room (cooking, people, humidity) is the likely cause; it was not measured | REQ-FUN-004 |
| Decision | **Coefficient kept at 0** (author, 2026-11-17). Over 3 degC the slopes give at most about 5 raw of correction, less than the evening change that is not caused by the temperature, and they cannot be extended to 0 .. 50 degC. A coefficient fitted on these data would add an error (FMEA F48). To measure again with a wider swing (a heated room, then a cold one) | REQ-FUN-004 |
| Conversion against the room thermometer | 2026-11-15 11:48: raw 417, 17.4 degC against 17.3. 2026-11-17 morning: raw about 422, 17.6 degC against 17.0. 2026-11-17 noon: raw 426, 18.1 degC against 17.9. 2026-11-17 afternoon: raw 430, 18.5 degC against 20.1 with the thermometer elsewhere in the room, then 18.7 with the thermometer moved next to the sensor. All within 1 degC when both sit at the same place; the room itself varies by more than 1 degC from one spot to another | REQ-FUN-004 |
| Buffer | **Pass**: `STATUS 1 40 115 40 426 1` with the 1 MΩ pull-down fitted, `STATUS 1 41 118 41 426 1` with it removed from the breadboard: the same 426. The module output is buffered; the pull-down only acts when the sensor is unplugged. Pull-down fitted again after the test | REQ-FUN-004, HW-005 |
| Zero offsets | From the same rows plus 2026-11-15 01:13 to 11:55 (683 readings, sensors in clean air, both preheats over): MQ-5 raw 111 to 139 (median 116), MQ-2 raw 35 to 49 (median 38). Both minimums were seen the night of 2026-11-15, 02:18 to 05:33, in NORMAL with no restart between rows; the daily minimum then stayed at 111 to 112 (MQ-5) and 37 to 38 (MQ-2). The old offsets (MQ-5 113, MQ-2 0) made clean air read about 4 %LEL, all from the MQ-2. New offsets, the lowest values (author, 2026-11-17): MQ-5 111, MQ-2 35, on `day-5-fix-zero`. Clean air then reads 0 to 2.8 %LEL; the median was refused, as it would hide the first 0.3 to 0.5 %LEL of a leak (FMEA F45) | REQ-FUN-003 |
| Zero offsets on the board | **Pass**: after flashing `day-5-fix-zero`, `STATUS 1 5 115 40 431 1` in clean air: NORMAL, 0.5 %LEL (MQ-2 raw 40, 5 above its zero of 35; MQ-5 raw 115, 4 above 111), against about 4 %LEL with the old offsets | REQ-FUN-003 |
| Range after the flash | **Pass**: after flashing `day-5-fix-temp-range`, `RESET`, `CONFIG`, then `MODE 1` at 120 s (entries 82 to 84); `STATUS 1 40 118 40 426 1`: raw 426 valid in 217 .. 769 | REQ-FUN-004 |

## Day 5 — temperature pull-down (2026-11-15)

Firmware: `day-5-temp` at `5af5e7e`. 1 MΩ pull-down from Arduino A3 to Arduino
GND on the breadboard (HW-005), temperature SIG on the same row.

| Check | Result | Requirement |
|---|---|---|
| Sensor plugged | **Pass**: `STATUS 1 37 117 37 441 1`: raw 441, about 19.3 degC (sensor near the board, so about 2 degC high) (the module output is buffered, so the pull-down does not change the reading; see the conversion check below), inside 0 to 50 degC; `temp valid` 1 | REQ-FUN-004, HW-005 |
| Conversion check | 11:48, sensor moved 20 to 30 cm away from the board at 11:40: raw 417 against 17.3 degC on the room thermometer. The divider alone gives 17.4 degC; a calculation with the pull-down in parallel gave 19.3 degC, wrong. So the module output is buffered, and the range limits move to 217 .. 769 (0 to 50 degC) on `day-5-fix-temp-range`. Near the board the sensor read about 2 degC too high (heat of the MQ heaters and the board). Confirmed on 2026-11-17 with the pull-down in and out (section "temperature coefficient and buffer") | REQ-FUN-004 |
| Sensor unplugged (SIG off) | **Pass**: `STATUS 1 37 117 37 3 0`: the pull-down holds A3 at 3, out of the valid range, `temp valid` 0. Before the pull-down the same test read 53 and valid (FMEA F48) | REQ-FUN-004, HW-005 |

## Day 5 — power-up and reset loop (2026-11-15)

Firmware: `day-5-temp` at `4faff2c`. Log entries 74 to 110, then 0 to 4 (the
111-entry ring wrapped).

| Check | Result | Requirement |
|---|---|---|
| Start on USB alone | **Pass (FAULT as specified)**: with the USB cable plugged before the 9 V jack, `BANDGAP 268` at 1 s then `FAULT 1` (entries 88 to 92 and 104). 268 is an AVcc of about 4.2 V: the USB port of the PC cannot supply the two heaters (the author checked it: USB holds the LCD, not the sensors). The earlier `BANDGAP 266` and `267` (entries 51 and 69) had the same cause | REQ-SAF-004 |
| Jack first, then USB | The board starts normally, but Windows shows an unknown USB device (the board's USB chip is not recognised). Not a firmware matter. Procedure kept: USB, then jack, then RESET (README, "Power-up order") | — |
| USB, jack, RESET | **Pass**: after the reset the board starts on the jack, warm-up, then `MODE 1` at 120 s (entries 2 to 4) | REQ-SAF-004, REQ-ALM-006 |
| Reset loop | **Pass**: the fourth short start in a row entered FAULT with `FAULT 5` (entries 83, 102, 107 and 0), and each start kept its `RESET` and `CONFIG` entries. After 3 minutes powered and one RESET, the board started normally | REQ-SAF-011 |
| Display at a start on USB alone | `DISPLAY 0` twice (entries 78 and 97), both during the USB-only starts: the LCD did not answer at the low supply. The detector ran on without it, as specified | REQ-HMI-001 |

The first-check delay of 1 s (`4faff2c`) was based on a wrong cause (the AREF
capacitor): the reading was still 268 at 1 s, because the supply itself was low.
The delay was reverted with the author's agreement: the check runs at start-up
again, as REQ-SAF-004 states.

## Day 5 — temperature input and status command (2026-11-15)

Firmware: `day-5-temp` at `f565f15`. Grove Temperature Sensor v1.2 wired with
Dupont wires: VCC to Arduino 5V, GND to Arduino GND, SIG to Arduino A3.

| Check | Result | Requirement |
|---|---|---|
| Status command | **Pass**: `STATUS 1 37 114 37 433 1`: NORMAL, 3.7 %LEL (the MQ-2: raw 37 with its zero at 0), MQ-5 raw 114 (just above its zero of 113), MQ-2 raw 37, temperature raw 433. Opening the serial port did not reset the board (the state was NORMAL, not WARMUP) | REQ-LOG-005 |
| Temperature input | **Pass**: raw 433 is a thermistor of about 136 kOhm, that is about 18.7 degC (B = 4275), in the valid range; `temp valid` 1. The room thermometer read 18.8 degC at the same time | REQ-FUN-004 |
| Temperature unplugged | **Fail (as feared, FMEA F48)**: SIG wire off A3, `STATUS 1 37 114 37 53 1`: the floating input read 53, just inside the valid range (about -25 degC), so `temp valid` stayed 1. Harmless while the coefficient is 0; must be fixed before it is raised | REQ-FUN-004 |

## Day 5 — second night run (2026-11-14 to 2026-11-15)

Firmware: `main` at `863eb47` (stuck-only FAULT that ends by itself, PEAK record,
cycle end time), normal build. Both MQ sensors in clean air. Log dumped in the
morning (entries 17 to 56).

| Check | Result | Requirement |
|---|---|---|
| Stuck-only FAULT | **Pass**: three `FAULT 6` episodes (at 2601 s, 3712 s and 6624 s), each with both channels stuck; each ended by itself 2 to 4 s later (`RECOVERED`, `MODE 1`), with no restart | REQ-SAF-003, REQ-SAF-007, FMEA F46 |
| Single stuck channel | **Pass**: the MQ-2 alone was stuck four times (`CHANNEL 1` then `RECOVERED 1`); the detector stayed in NORMAL on the MQ-5 | REQ-SAF-003 |
| Overrun detection | **Pass for normal running**: no `OVERRUN` entry over the run, the first one with the real cycle end time. The forced overrun (bench build) is still open | REQ-SAF-008 |
| Log volume | About 25 entries in about 1 h 50 min of events, then no event until the next start. The 111-entry ring keeps the night | REQ-LOG-001, REQ-LOG-003 |
| Bandgap at a start | **To explain**: one start logged `BANDGAP 266` then `FAULT 1` at 0 s (entries 49 to 53). 266 means AVcc about 1.1 × 1023 / 266 = 4.2 V, below the tolerance. The next start was normal. **Explained on 2026-11-15**: the board had started on USB alone, which cannot supply the two heaters (4.2 V); the FAULT was right (section "power-up and reset loop") | REQ-SAF-004 |

The entries 0 to 16 are the simulation-build test of the same day.

## Day 5 — simulation build (2026-11-14)

Firmware: `gasguard_sim.hex` built by `make avr-sim` from `main` at `7f41634`,
flashed with `tools/flash.ps1 -Bench`. Grove Rotary Angle Sensor on A2 in place
of the MQ-5 channel; A1 read as usual. Validated by the author.

| Check | Result | Requirement |
|---|---|---|
| Potentiometer drives the MQ-5 channel | **Pass**: NORMAL, ALARM_1, ALARM_2 and the return below the hysteresis follow the potentiometer | REQ-FUN-006, REQ-ALM-001..004 |
| Potentiometer at 0 V (open circuit) | **Pass**: the channel is excluded; A1 still answers to gas and breath | REQ-SAF-002, REQ-FUN-005 |
| Recovery of the channel | **Pass, as specified**: the channel comes back 2 to 3 minutes after 0 V. Turned to full scale first, the potentiometer read as a short circuit (raw ≥ 1018), which restarts the 600 valid samples (60 s) of REQ-SAF-002; the author keeps 60 s | REQ-SAF-002 |
| Gas test record (`PEAK`) | Not run | REQ-LOG-001 |

The sensor that answered to breath and gas during this test is the MQ-2: the
author confirmed that MQ-2 - AO is wired to Arduino A1, the only gas input this
build reads besides the potentiometer. The wiring matches docs/02 §2.

## Day 5 — dead heater (2026-11-14)

Voltage measurement only, with the multimeter; the firmware does not matter.
Question: is a sensor whose heater is dead seen as a fault, or does it look like
calm air (FMEA F03)?

| Check | Result | Requirement |
|---|---|---|
| MQ5 - VCC unplugged, MQ5 - AO read on Arduino A0 ↔ Arduino GND | **Pass**: 0 V after 10 minutes, below the 0.025 V open-circuit limit (`DIAG_OPEN_MAX` = 5 raw). A dead heater reads as an open circuit, so the channel is excluded within 5 samples and, with both channels out, the FAULT latches | REQ-SAF-002, REQ-SAF-003 |

Not covered: a sensing element that ages while its heater still works, and the
MQ-2 (same Grove module type, not measured). The monthly gas test covers both.

## Day 5 — full firmware on the board (2026-11-13)

Firmware: `main` at `60ac2b2` (button read as active high), flashed with
`tools/flash-monitor.ps1`. Supply: 9 V jack, 1 A, and USB. Both MQ sensors wired.

| Check | Result | Requirement |
|---|---|---|
| Supply under load | 5V-GND 5.12 to 5.15 V and AREF-GND 5.15 V, both heaters on | HW-003 |
| `log` command | Pass: the dump works. The line must end with `\n` (a `\r` alone is ignored); the first line after opening the port reads `ERR` (stray byte at port open) | REQ-LOG-004 |
| Event log across resets | Pass: entries kept over 8 boots, the ring wraps after 32 | REQ-LOG-001 |
| Reset cause | Logged as `4` (unknown) at every boot: the bootloader clears the flags (F23) | REQ-SAF-006 |
| Configuration | `CONFIG 2` (defaults): the EEPROM was never written | REQ-CFG-002 |
| Display missing at boot | Pass: with SCL unplugged, `DISPLAY 0` is logged and the detector runs | REQ-HMI-001 |
| Channel fault | Pass: MQ-2 wire off, `CHANNEL 1` logged, the detector goes on with the MQ-5 and reaches ALARM_1 after the warm-up (uncalibrated MQ-5 reads about 11.5 %LEL) | REQ-SAF-002 |
| Bandgap check | **Fail (false fault)** with `60ac2b2`: `FAULT 1` at 0 s on 6 boots and at 61 s on one, with a correct supply and no channel fault. **Pass** with `day-5-fix-bench` (`0648f81`, ten conversions discarded): 6 boots without `FAULT` or `BANDGAP`, and one run past 120 s (so through the 60 s check) | REQ-SAF-004, F43 |
| LCD in FAULT | Amber blink seen. **Fail** with `60ac2b2`: line 1 read `FAULTP` (end of `WARMUP` kept). **Pass** with `e5435f1` (rows filled with spaces): `ALARM 1` shown with no extra letter | REQ-HMI-001 |
| FAULT buzzer | Pass: one beep every 5 s; the short press does not silence it (by design, REQ-HMI-004 covers the alarms, not FAULT) | REQ-HMI-003 |
| Warm-up end | Pass: `MODE 1` (NORMAL) then `MODE 2` (ALARM_1) at 120 s, with the uncalibrated MQ-5 at about 11.5 %LEL. Run before 2026-11-19: with REQ-ALM-007 the same reading now gives `WARMUP +1 MIN` for up to 60 s; checked on 2026-11-19, see "Day 5 — warm-up extension" | REQ-ALM-006, REQ-ALM-007 |
| Button short press in ALARM_1 | Pass: the buzzer stops, the display stays on `ALARM 1` | REQ-HMI-004 |
| Button long press in ALARM_1 | Pass: 3 s press, no change of state or buzzer (by design: the long press acts only in ALARM_2 and NORMAL) | REQ-HMI-005 |
| Calibrated start (`298db0b`) | Pass: after the warm-up the detector reaches NORMAL with the MQ-5 offset at 113 | REQ-FUN-003 |
| Touch 3 s in NORMAL | Pass: MAINTENANCE entered, yellow backlight (looks orange on this module), automatic return to NORMAL after 10 min. Run before 2026-11-17: the refusal of the touch from 8.0 %LEL up (REQ-HMI-008) passed on the board on 2026-11-19, see "Day 5 — warm-up extension" | REQ-HMI-008, REQ-HMI-010 |
| Button long press in NORMAL | Pass: the functional test runs, the buzzer beeps. Relay step not seen: no relay wired | REQ-HMI-006 |
| ALARM_2 with lighter gas (unlit) on the MQ-5 | Pass: up to 51.6 %LEL (first try) and 88 %LEL (second try), ALARM_2 entered, red backlight, buzzer 4 beeps per second | REQ-ALM-002, REQ-HMI-002, REQ-HMI-003 |
| ALARM_2 short press | Pass: the buzzer stops, then sounds again after 60 s. Run with the rule before 2026-11-17 (each press restarted the 60 s); the new rule (60 s per alarm, from the first press) is host-tested and still to run on the board | REQ-HMI-004 |
| ALARM_2 latch and reset | Pass: the state stays ALARM_2 after the gas is gone; a 3 s press between 8 and 10 %LEL is refused (above AL1 − hysteresis); the same press below 8 %LEL resets the latch | REQ-ALM-004, REQ-HMI-005 |
| Night run (firmware: `day-5-fix-reset-loop` working tree, flashed at about 22:10; 13 h) | **Fail (false fault)**: both channels declared stuck and back again many times, each `CHANNEL` exactly 600 s after the previous `RECOVERED` of the same channel; values stable within 1 LSB for up to 2 h 10. Both channels out at once gives FAULT, seen again on the morning of Day 5+1 (display 0 %LEL, then FAULT latched). The author keeps the 10 min window; a FAULT caused only by stuck channels now ends by itself (REQ-SAF-007, F46). To check over a night | REQ-SAF-003, REQ-SAF-007 |
| Display dark after a flash | The display stayed off for the whole first run (about 13 h), then worked after the next start. Probable cause, not confirmed: a reset in the middle of an I2C transfer leaves the LCD holding SDA low | REQ-HMI-001 |
| Reset in the morning | The run ended after 47 024 s (about 13 h, near 11:15) with `RESET 4`. Probable cause: the PC was switched on and the USB enumeration reset the Uno; the watchdog is not proven | REQ-SAF-005 |
| Unexplained channel event | With `60ac2b2`, `CHANNEL 0` at 832 s then `RECOVERED 0` at 1111 s (MQ-5). Explained by the night run: the stuck check (10 min window) declared the MQ-5 stuck about 10 min after the warm-up. Not a wiring fault | REQ-SAF-002 |

## Day 3 — first bench session (2026-11-05)

Firmware: bring-up program on branch `day-3-bringup` (commit `d577f30` and later),
with the I²C STOP fix from `day-3-fix-i2c-stop` (`2d0d056`).

### Power

| Check | Setup | Result |
|---|---|---|
| 5V-GND on the Uno, USB port | Only USB | 4.53 V (other USB port: same) — below the 4.75 V USB minimum |
| 5V-GND on the breadboard rail | Wall adapter, no sensor | 4.75 V |
| 5V-GND with the MQ5 heater | Wall adapter, MQ5 on | **4.50 V** — the supply sags by 0.25 V with one heater |
| Supply for the Uno | 9 V barrel jack, 1 A | Fitted (Day 5): 5.12 to 5.15 V on the 5V pin with both heaters on |

### Hardware pull-downs and inputs (HW-001)

| Check | Result |
|---|---|
| A0 to GND with the 100 kΩ pull-down, no sensor | 0 V |
| A1 to GND with the 100 kΩ pull-down, no sensor | 0 V |
| A0 with the MQ5 AO wire removed | 0 V |
| A0 with the MQ5 AO wire connected | Responds. Still drifting during the preheat: 1.41 V at 13:57 the first day, 0.63 V at 18:00, 0.71 V at 23:09 (night), 0.56 V at 11:08 and 12:10 next day, 0.52 to 0.55 V from 15:26 to 16:38. Temperature recorded from 11:08 the next day: 17.3 to 20.4 °C. Earlier readings were at about 20 °C (estimate, not recorded) |
| MQ5 baseline (provisional) | **Provisional, not validated**: 0.56 V (about 115 on the ADC), at 20 °C, after about 17 h of preheat. After about 27 h the board itself read about 122 (12.2 %LEL with no offset) for 0.56 V on the meter, about 10 LSB more than 0.56 V / 5.15 V × 1023 = 111. Cause not found (meter accuracy, or AVcc lower than the 5V pin under load); the offset is taken from the board reading, which is what the firmware uses. Offset set to 113 on the MQ-5 (`FIRMWARE_ZERO_RAW_MQ5`, Day 5, approved by the author), the low end of the drift; MQ-2 offset stays 0 (0.44 V, still in preheat). Confirm both after 48 h of continuous power (FMEA F45). Done on 2026-11-17: MQ-5 111, MQ-2 35 (section "temperature coefficient and buffer", row "Zero offsets") (REQ-FUN-003) |

### I²C bus (REQ-HMI-001, REQ-HMI-002)

| Check | Result |
|---|---|
| Scan before the STOP fix | No device answered (STOP not awaited, next START lost) |
| Scan after the STOP fix | 0x3E, 0x62 and 0x70 answer |
| LCD init and text | Pass: "GasGuard" on line 1, "bring-up OK" on line 2 |
| Backlight colour | Pass: green (NORMAL) |

### Firmware start-up

| Check | Result |
|---|---|
| Boot banner on UART at 38400 baud | Pass |
| Heartbeat once per second | Pass |
| Bandgap raw value (REQ-SAF-004) | **Open**: printed on each heartbeat; to record with the supply voltage measured at the same time |

### Still open (not run on the board)

| Check | Why it matters | Reference |
|---|---|---|
| Relay pin D5 state at reset, before any init | Floating input at reset could energise the coil | F21 (done on Day 5, 2026-11-17) |
| Watchdog reset timing with the longest blocking step | Must stay below 500 ms | F22 |
| Power-on reset cause (PORF and BORF) | Reported as unknown when both flags are set | F23 |
| Buzzer on D6 | Driver is host-tested only | REQ-HMI-003 |
| Button on D2 with the 30 ms debounce | Driver is host-tested only | REQ-HMI-007 |
| Second MQ on A1 and its pull-down | Not wired yet | HW-001, HW-003 |
