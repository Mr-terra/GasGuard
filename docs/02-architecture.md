# GasGuard — Software Architecture

## 1. Layered design

```
┌──────────────────────────────────────────────────────────┐
│ main.c        boot sequence, cooperative scheduler, WDT  │
├──────────────────────────────────────────────────────────┤
│ app/          detector state machine, alarm logic, CLI,  │
│               HMI logic, maintenance, self-test          │  ← pure C, no AVR headers
├──────────────────────────────────────────────────────────┤
│ services/     filter, calibration, diagnostics, config   │
│               (CRC, A/B copies), event log, scheduler,   │
│               zero watch, zero calibration               │  ← pure C, no AVR headers
├──────────────────────────────────────────────────────────┤
│ hal/          interfaces (.h only): adc, gpio, i2c,      │
│               eeprom, timer, uart, wdt, reset_cause,     │
│               stack                                      │
├───────────────────────────┬──────────────────────────────┤
│ hal/*/*_avr.c  ATmega328P │ hal/*/*_fake.c  test fakes   │
│ register-level drivers    │ (scriptable ADC, fake EEPROM │
│                           │  in RAM, fake clock…)        │
├───────────────────────────┴──────────────────────────────┤
│ drivers/      lcd_rgb (Grove LCD over hal_i2c), buzzer,  │
│               relay, button (debounce)                   │
└──────────────────────────────────────────────────────────┘
```

**Rule:** dependencies only go downwards. `app/` and `services/` never include
`<avr/*.h>`. This is what makes ≥ 90 % of the logic testable on a PC
(REQ-NFR-001) and is the main design argument of the project.

## 2. Hardware mapping (Grove Base Shield v2.1)

| Grove port | Pin | Module | Use |
|---|---|---|---|
| A0 | PC0 / ADC0 | MQ-5 generic module (AO) | Natural gas / LPG channel |
| A1 | PC1 / ADC1 | MQ-2 generic module (AO) | Combustible gas / smoke channel |
| A2 | PC2 / ADC2 | Rotary potentiometer | Gas simulator (simulation build) |
| A3 | PC3 / ADC3 | Temperature sensor | Compensation |
| D2 | PD2 | Button | Ack / reset / functional test |
| D3 | PD3 | Touch sensor | Maintenance mode entry |
| D5 | PD5 | Relay | Alarm contact output (fail-safe) |
| D6 | PD6 (OC0A) | Buzzer | Audible alarm |
| I2C | PC4/PC5 | Grove LCD RGB Backlight v4.0 | LCD @0x3E, RGB @0x62 |
| UART | PD0/PD1 (USB) | — | Log dump, CLI, debug |

> Verify the LCD RGB controller address with an I2C scan on day 3:
> v4.0 boards use 0x62; v5.0 boards use 0x30.

### 2.1 Gas sensor wiring (generic MQ modules, VCC / GND / DO / AO)

The MQ modules are not Grove modules. Each one is connected to its Grove
analog port with a Grove → female Dupont cable, **wire by wire by colour**,
through the breadboard:

| Grove wire | Signal on the shield port | MQ module pin |
|---|---|---|
| Yellow | SIG1 → A0 (port A0) / A1 (port A1) | **AO** |
| Red | 5 V | **VCC** |
| Black | GND | **GND** |
| White | SIG2 → A1 (port A0) / A2 (port A1) | **not connected — insulate** |

- **White wire:** on port A0 it is wired to the A1 pin, on port A1 to the A2
  pin. Connecting it to the module's DO output would fight the other channel
  or the simulator. It stays unconnected (HW-002).
- **DO output unused:** it is a fixed analog comparator; thresholds,
  filtering and hysteresis are done in software.
- **Pull-down 100 kΩ** between each gas input (A0, A1) and GND, placed on the
  **Arduino side** of the cable (HW-001). Without it, an unplugged cable leaves
  the ADC input floating and the reading is random instead of ≈ 0, which
  defeats REQ-SAF-002. 100 kΩ is large compared with the module's load
  resistor, so the measurement error is negligible.
- **Power:** each MQ heater draws ≈ 150 mA; never connect more than 2 MQ
  modules at once (HW-003). On the bench a supply sagged by 0.25 V with one
  heater on, so the board is powered from the 9 V jack (1 A): 5.12 to 5.15 V on
  the 5V pin with both heaters on (docs/test-report.md).

### 2.2 Hardware requirements

These are verified on the bench (`docs/05-verification-plan.md` §4), not in
code, so they use the `HW-` prefix instead of `REQ-`.

| ID | Requirement |
|---|---|
| HW-001 | Each gas sensor input shall have a 100 kΩ pull-down to GND on the Arduino side of the cable. |
| HW-002 | The second signal wire of each Grove cable shall be left unconnected and insulated. |
| HW-003 | No more than 2 MQ sensors shall be powered from the board at the same time. |
| HW-005 | The temperature input (A3) shall have a pull-down resistor to GND on the Arduino side of the cable, so that an unplugged sensor reads 0 (1 MΩ, FMEA F48). |
| HW-006 | The extended fuse of the ATmega328P shall set the brown-out level to 4.3 V (`efuse = 0xFC`, BODLEVEL `0b100`). It is written once with an ISP programmer (the bootloader cannot write fuses) and checked with `#b` in the bench image (FMEA F13). **Approved by the author on 2026-11-29, planned for version 2** (PLAN.md): no ISP programmer on the bench; the board still has the Uno default, 2.7 V (`BENCH EFUSE 253 2700`). |

**Proposed, not yet approved (Day 5 review, FMEA F21), HW-004:** the relay
input (SIG of the relay module) should have a 10 kΩ pull-down to GND. While the
MCU is held in reset, its pins float, and without the pull-down the coil may
stay energised (healthy output while the detector is down). It is a hardware
change and a new requirement: it needs the author's approval before it becomes
a requirement, and it is measured on the bench (docs/test-report.md).

## 3. Detector state machine

INIT and SELF_TEST are the boot sequence of `main.c` and `firmware_boot()`,
not states of the detector (`docs/01` §3): INIT sets the relay low, logs the
reset cause and loads the configuration; SELF_TEST initialises the channels,
paints the stack and counts the start. A failed step stops the boot before the
watchdog is fed, so the board resets and tries again (REQ-SAF-005, REQ-SAF-011).
The detector itself starts in WARMUP.

```
            power-on
               │
             INIT ──(reset cause, config load)──► SELF_TEST ──fail──► watchdog reset
                     (boot sequence, not a           │ pass
                      detector state)                ▼
                                                  WARMUP
                                                     │ timer
                                                     ▼
     MAINTENANCE ◄──touch 3 s── NORMAL ──≥AL1 x3──► ALARM_1     FAULT
          │  (10 min max)        ▲  ▲                  │          ▲
          └──────────────────────┘  └──<AL1-hyst x10───┘          │
                                                       │≥AL2 x3   │
                                                       ▼          │
                                                    ALARM_2 ──────┘
                                                  (latched, reset
                                                   by long press)
   WARMUP ──timer, gas ≥ AL1 and < AL2──► WARMUP extended once by 60 s, shown as
          `WARMUP +1 MIN`; it ends early when the gas falls below AL1 or reaches
          AL2 (REQ-ALM-007)
   NORMAL ──≥AL2 x3──► ALARM_2 directly: in NORMAL the AL2 count is checked
                       before the AL1 count (REQ-ALM-002)
   NORMAL ──touch 3 s while gas ≥ AL1 − hysteresis──► request dropped, NORMAL kept (REQ-HMI-008)
   Any state ──(all sensors faulty / ADC fault / overrun x3 / stack)──► FAULT
   Any state ──(every sensor only stuck: calm air)──► FAULT (stuck only)
   FAULT (stuck only) ──(a sensor in use again)──► previous state, or ALARM_1 /
                         ALARM_2 at once when the filtered gas is already above
                         AL1 / AL2 (REQ-SAF-007). The filter of a channel left out
                         keeps its history, so one wild sample cannot do it.
```

The state machine is a single `switch` on an `enum`, with one function per
transition guard. Each transition writes one event-log entry.

### 3.1 Zero calibration (REQ-CAL-001..005, Day 6)

The calibration is not a detector state: it runs beside NORMAL in
`services/zerocal`, and detection, alarms and relay keep working with the
stored offsets the whole time (REQ-CAL-002). `app/firmware` drives it once per
sample, after the fault report.

```
 IDLE ──button + touch held 5 s in NORMAL──► RUNNING (72 h)   log CAL 0 0
   ▲                                           │ keeps the lowest filtered raw
   │                                           │ value of each usable channel
   │◄── cancel: ALARM_1, ALARM_2, MAINTENANCE, FAULT not stuck-only,
   │    channel open / shorted / unread        log CAL 2 <reason>
   │                                           │ 72 h
   │◄── refused: new offset > ceiling, │new − old│ > 30 raw, or a channel
   │    without a usable sample        log CAL_ZERO ×2, CAL 3 <channel>
   │                                           ▼
   │                                        DECISION (10 min)  log CAL_ZERO ×2
   │◄── long press in NORMAL: config_store ──► log CAL 1 0 (or CAL 5 0 on a failed write)
   └─── no long press in 10 min ───────────► log CAL 4 0
```

- **Gesture lock** (`hmi_combo_step`): the two presses must start less than
  1 s apart, so an input stuck held starts nothing and locks nothing (F26).
  While the button and the touch are held together, the long press of each does nothing in NORMAL (no functional test,
  no MAINTENANCE) until both are released. The ALARM_2 reset still works.
- **Accept**: during the decision a long press in NORMAL stores the offsets and
  does not start the functional test. On success the RAM configuration, the
  calibration of each channel and the zero watch (REQ-FUN-007) are reset to the
  new offsets and `RECAL` clears; on a failed write the old offsets stay.
- **Cancel reasons** (`CAL 2 <detail>`): the detector state (2 ALARM_1,
  3 ALARM_2, 4 FAULT, 5 MAINTENANCE), or 8 + channel (8 MQ-5, 9 MQ-2) for a
  channel out for an open circuit, a short circuit or a read error. A channel
  out only because it is stuck and the stuck-only FAULT do not cancel (ADR-9).
  A reset ends the run without a log entry (the run is in RAM only).
- **Log entries**: `CAL` (code 12) packs the step in the top 4 bits and the
  detail in the low 12 (0 START, 1 STORED, 2 CANCELLED, 3 REFUSED, 4 TIMEOUT,
  5 STORE_FAILED); `CAL_ZERO` (code 13) packs the channel and the measured
  offset (4095: no usable sample in the 72 h, so refused). They wait in a 4-entry queue and are written one per sample, never in
  a sample that wrote a `PEAK` (F47, F58).
- **Display** (line 1, NORMAL only): `NORMAL CAL 72H` with the hours left,
  rounded up; during the decision `Z 111>108 35>33` (old>new, MQ-5 then MQ-2,
  cut at 16 characters). The functional test and the warm-up extension take
  priority; `RECAL` shows only when no calibration is active.
- **Known limitation** (F57): if the 72 h end during a stuck-only FAULT, the
  decision is neither shown nor acceptable, and it times out. A long press made
  in NORMAL is carried out at the next sample, even if a stuck-only FAULT came
  in between. A corrupted calibration state latches FAULT code 2 (internal).

## 4. Scheduling

Cooperative, time-triggered loop driven by a 1 ms Timer2 tick. The
tasks run in this order in each cycle (`main.c`):

| Task | Period | Content |
|---|---|---|
| `TASK_SAMPLE` | 100 ms | ADC read of all channels, filter, diagnostics, state machine step, zero watch and calibration, log |
| `TASK_HMI` | 50 ms | Button and touch: debounce, presses, calibration gesture |
| `TASK_OUTPUT` | 25 ms | Relay output, buzzer pattern |
| `TASK_DISPLAY` | 500 ms | LCD and backlight: only what changed is written |
| `TASK_HEALTH` | 1 s | Stack watermark, bandgap check (at 2 s, then every 60 s; a bad value is confirmed 1 s later), start counter cleared 60 s after the warm-up (REQ-SAF-011) |
| `TASK_CLI` | 10 ms | UART command parsing (non-blocking) |

Overruns are checked at the end of every cycle, not in a task (REQ-SAF-008).
No task may block. The watchdog is kicked once per loop, only if every task due
in that loop has returned (REQ-SAF-005).

## 5. Memory budget (targets)

| Resource | Budget |
|---|---|
| Flash | ≤ 26 214 B (80 % of 32 KB, REQ-NFR-005) |
| SRAM static | ≤ 1 228 B (60 % of 2 KB, REQ-NFR-005), leaves ≥ 800 B for stack |
| EEPROM | Config A @0 (14 B), Config B @14 (14 B): thresholds, hysteresis, warm-up and the two zero offsets, CRC-16; log head @28 (1 B), log @29 (110 × 9 B), start counter @1019 (2 B: count and its complement, REQ-SAF-011); 1021 of 1024 B used (ADR-11) |

## 6. Key design decisions (ADR summary)

| # | Decision | Reason |
|---|---|---|
| ADR-1 | Bare-metal C, no Arduino framework | Shows register-level understanding; Arduino core is C++ |
| ADR-2 | Cooperative scheduler, no RTOS | Deterministic, analysable, fits 2 KB RAM |
| ADR-3 | HAL with host fakes | Testability on PC, CI without hardware |
| ADR-4 | Normally-energised relay | Power loss or firmware crash = alarm side (fail-safe) |
| ADR-5 | Max of valid channels | Conservative: never under-report |
| ADR-6 | Fixed-point arithmetic (0.1 %LEL units, `int16_t`) | No float on AVR: smaller, faster, deterministic |
| ADR-7 | Relay energised only in WARMUP, NORMAL and MAINTENANCE (MAINTENANCE holds the last healthy state, REQ-HMI-009); de-energised in ALARM_1 too | Early warning beats a missed warning. A false alarm costs a nuisance; a missed one can cost a life (H1 > H2). REQ-SAF-001 does not name ALARM_1, so this is the fail-safe reading. |
| ADR-8 | FAULT is latched until a restart, except a FAULT whose only cause is stuck sensors | A real fault (open, short, ADC, timing, stack) needs an operator. A channel comes back on its own (REQ-SAF-002, REQ-SAF-003). A FAULT caused only by stuck sensors is calm air most of the time: it ends by itself when a sensor moves (REQ-SAF-007, Day 5), and the monthly gas test covers a sensor that is really dead. |
| ADR-9 | A calibration is not cancelled by a channel out only because it is stuck, nor by the stuck-only FAULT (REQ-CAL-003) | Bench hardware: in clean calm air the MQ sensors stay within 1 LSB for more than 10 minutes (two stuck FAULTs in one hour, test report 2026-11-29), so a 72 h calibration that stopped on them would never end. **Tied to the MQ sensors**, decided by the author on 2026-11-29: with sensors whose output is stable and self-diagnosed (catalytic or infrared), both the stuck check and this rule are re-evaluated. |
| ADR-12 | The zero watch (REQ-FUN-007) counts a channel out only because it is stuck, and never counts the warm-up | Bench hardware: in clean calm air the MQ sensors stay frozen for long periods (F46), and that frozen value is exactly the clean air the watch compares with the zero; excluding it would hide most `ZERO_LOW` events. The preheat readings are not clean air, so the hour starts when WARMUP ends. A channel really frozen under its zero (element dead with a working heater) would also show `RECAL`; recalibrating it would move its zero down, the safe direction (it reads higher), and the monthly gas test is what proves the sensor responds (F03). **Tied to the MQ sensors**, decided on 2026-11-30 with REQ-FUN-007 (Day 6): re-evaluated with ADR-9 if the sensors change. |
| ADR-10 | Span compiled in, only the zero offsets are calibrated on the board (REQ-FUN-003) | Bench hardware: no reference gas, so the span cannot be measured. **Not a method for a product**, decided by the author on 2026-11-29: a real detector calibrates its span with a certified reference gas at commissioning and checks it at each periodic gas test (IEC 60079-29 series). |
| ADR-11 | Zero offsets stored as two 16-bit fields in each configuration copy; the log goes from 111 to 110 entries (REQ-LOG-001) | The 1 KB EEPROM of the ATmega328P is full: two copies of 14 bytes (0 to 27), the log head (28), 110 entries of 9 bytes (29 to 1018) and the start counter (1019 to 1020) leave 3 bytes free; with 111 entries the offsets do not fit, even on one byte each. Decided by the author on 2026-11-29. The layout moves: after the first flash of this firmware both old copies read as invalid, so every start uses the defaults (the bench values) and logs `CONFIG 2`, as now, until a calibration stores a configuration (REQ-CAL-005); the old log is lost once, and the start counter usually reads 0 (at worst a high count gives one nuisance `FAULT 5`); no migration code. A configuration stored by a product image stays valid in the simulation image (MQ-5 zero 111 against 36): erase the EEPROM when switching between the two. **Tied to the MCU**: a product would add an external EEPROM or FRAM with margin. |
