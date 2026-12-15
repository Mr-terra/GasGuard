/**
 * @file firmware.h
 * @brief Firmware application layer: boot, sampling, operator inputs, detector, outputs, event log.
 *
 * The functions here do not touch the registers: they call the HAL, the drivers
 * and the services, so the whole chain runs on the PC with the fakes. main.c
 * only sets up the board and calls these functions from the scheduler.
 *
 * @req REQ-SAF-006 REQ-SAF-007 REQ-SAF-008 REQ-SAF-009 REQ-ALM-001 REQ-SAF-001
 * @req REQ-HMI-004 REQ-HMI-005 REQ-HMI-006 REQ-HMI-007 REQ-HMI-008 REQ-HMI-009 REQ-HMI-010
 * @req REQ-CAL-001 REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005
 */
#ifndef FIRMWARE_H
// DEV-02: include guard, not an unused macro
// cppcheck-suppress misra-c2012-2.5
#define FIRMWARE_H

#include <stdbool.h>
#include <stdint.h>

#include "app/cli/cli.h"
#include "app/detector/detector.h"
#include "app/hmi/hmi.h"
#include "common/gg_types/gg_types.h"
#include "drivers/button/button.h"
#include "hal/eeprom/eeprom.h"
#include "hal/reset_cause/reset_cause.h"
#include "services/calib/calib.h"
#include "services/config/config.h"
#include "services/diag/diag.h"
#include "services/eventlog/eventlog.h"
#include "services/filter/filter.h"
#include "services/zerocal/zerocal.h"
#include "services/zerowatch/zerowatch.h"

/** @brief ADC channels of the two gas sensors (docs/02-architecture.md §2). */
#define FIRMWARE_CHANNEL_MQ5 0u
#define FIRMWARE_CHANNEL_MQ2 1u
/**
 * @brief ADC inputs of the sensors. In the simulation build the MQ-5 channel reads
 * the potentiometer on A2 instead of A0 (REQ-FUN-006, bench tests without gas).
 */
#ifdef GG_SIM_POT
#define FIRMWARE_ADC_MQ5 2u
#else
#define FIRMWARE_ADC_MQ5 0u
#endif
#define FIRMWARE_ADC_MQ2 1u

/**
 * @brief Temperature input: Grove Temperature Sensor v1.2 on A3 (REQ-FUN-004).
 *
 * The module is an NTC thermistor (100 kOhm at 25 degC, B = 4275) above a 100 kOhm
 * resistor to GND, followed by a buffer: about 512 at 25 degC, lower when colder.
 * The buffered output is not loaded by the 1 MOhm pull-down on A3 (HW-005): on
 * the bench, raw 426 with the pull-down and without it, and three readings
 * within 1 degC of a room thermometer, as the divider alone gives. The
 * pull-down only acts when the sensor is unplugged: A3 then reads 0
 * instead of floating near the last channel read.
 * A reading outside FIRMWARE_TEMP_RAW_MIN .. FIRMWARE_TEMP_RAW_MAX (0 to 50 degC,
 * the range of a room) is invalid: unplugged or open reads 0, a short near 1023.
 * An invalid temperature never corrects the gas reading.
 */
#define FIRMWARE_ADC_TEMP 3u
#define FIRMWARE_TEMP_RAW_MIN 217u
#define FIRMWARE_TEMP_RAW_MAX 769u

/**
 * @brief Zero offset of each gas channel: the raw clean-air value, read as 0 %LEL (REQ-FUN-003).
 *
 * Bench values, compiled in until the calibration is stored in the configuration:
 * the lowest clean-air raw value seen by the ADC over 2.5 days of continuous
 * power (2026-11-15 to 17, 683 readings, both preheats over; both seen the night
 * of 2026-11-15, in NORMAL, no restart seen). Taking the lowest
 * value means clean air reads a little above 0 rather than a leak reading low
 * (FMEA F45). In the simulation build the MQ-5 channel reads the potentiometer:
 * its zero and gain map the bench end stops to 0 and 100 %LEL (see below).
 */
/* Simulation build only: the potentiometer on A2 has a 330 ohm resistor in series
 * on each supply wire (docs/07-hardware.md), so its end stops read 36 and 986 on
 * the bench (2026-11-27). Zero 36 and gain 270/256 map them to 0.0 and 100.1 %LEL:
 * the left end is clean air, the right end a full alarm, and both stay inside the
 * valid range (5 < raw < 1018), so turning the knob to an end gives no channel
 * fault. Other resistors need other values. One raw step is about 0.105 %LEL. */
/* The zero offsets are in the configuration (config_t.zero_raw, defaults
 * CONFIG_ZERO_MQ5_DEFAULT and CONFIG_ZERO_MQ2_DEFAULT); the gains stay compiled in
 * (REQ-FUN-003, ADR-10). */
#ifdef GG_SIM_POT
/** @brief Gain of the MQ-5 channel, Q8 (simulation: 270/256, right end stop at 100 %LEL). @req REQ-FUN-003 */
#define FIRMWARE_GAIN_Q8_MQ5 270u
#else
/** @brief Gain of the MQ-5 channel, Q8: one raw LSB above the zero is 0.1 %LEL. @req REQ-FUN-003 */
#define FIRMWARE_GAIN_Q8_MQ5 ((uint16_t)CALIB_GAIN_ONE)
#endif
/** @brief Gain of the MQ-2 channel, Q8: one raw LSB above the zero is 0.1 %LEL. @req REQ-FUN-003 */
#define FIRMWARE_GAIN_Q8_MQ2 ((uint16_t)CALIB_GAIN_ONE)

/** @brief Number of gas channels. */
#define FIRMWARE_CHANNELS 2u
/* The zero offset of a channel is read from config_t.zero_raw at the same index. */
#if (FIRMWARE_CHANNELS != CONFIG_CHANNELS) || (FIRMWARE_CHANNEL_MQ5 != CONFIG_CH_MQ5) || \
    (FIRMWARE_CHANNEL_MQ2 != CONFIG_CH_MQ2)
#error "The firmware channel indices must match the configuration zero offsets"
#endif
/* A PEAK log entry keeps the channel index in 4 bits (EVENTLOG_PEAK_CHANNEL_SHIFT). */
#if FIRMWARE_CHANNELS > 16u
#error "FIRMWARE_CHANNELS does not fit in the 4-bit channel field of a PEAK entry"
#endif

/**
 * @brief EEPROM address of the start counter, right after the event log (REQ-SAF-011).
 *
 * Two bytes: the count and its complement, so a corrupted counter reads as 0.
 * Derived from the log layout, so a larger log moves the counter with it.
 */
#define FIRMWARE_ADDR_START_COUNT (EVENTLOG_ADDR_ENTRIES + (EVENTLOG_ENTRIES * EVENTLOG_ENTRY_SIZE))
/* EEPROM layout (ADR-11): the log head follows copy B of the configuration, and
 * the 2-byte start counter after the log fits in the EEPROM. */
#if (CONFIG_ADDR_B + CONFIG_COPY_SIZE) != EVENTLOG_ADDR_HEAD
#error "The event log head must start right after configuration copy B"
#endif
#if (FIRMWARE_ADDR_START_COUNT + 2u) > HAL_EEPROM_SIZE
#error "The start counter does not fit in the EEPROM"
#endif
/** @brief Starts in a row that may end before FIRMWARE_STABLE_RUN_MS; the next one enters FAULT (REQ-SAF-011). */
#define FIRMWARE_SHORT_STARTS_MAX 3u
/** @brief Running time outside WARMUP after which the start counter is cleared, in milliseconds (REQ-SAF-011). */
#define FIRMWARE_STABLE_RUN_MS 60000u

/** @brief Extra warm-up when the gas is between AL1 and AL2 at the end of the warm-up, in milliseconds (REQ-ALM-007). */
#define FIRMWARE_WARMUP_EXTRA_MS 60000u

/** @brief Milliseconds per second, for the uptime stamps of the event log. */
#define FIRMWARE_MS_PER_S 1000u

/** @brief Stack watermark: a FAULT below this many free bytes (REQ-SAF-009). */
#define FIRMWARE_STACK_MIN_FREE 64u

/** @brief Maintenance mode ends by itself after this time, in milliseconds (REQ-HMI-010). */
#define FIRMWARE_MAINT_MAX_MS 600000u

/** @brief Bandgap measurement period, in milliseconds: every 60 s after the first one (REQ-SAF-004). */
#define FIRMWARE_BANDGAP_PERIOD_MS 60000u

/** @brief First bandgap measurement after the start, in milliseconds: the supply settles after it is plugged (REQ-SAF-004). */
#define FIRMWARE_BANDGAP_FIRST_MS 2000u

/** @brief Delay before a bad bandgap measurement is measured again, in milliseconds (REQ-SAF-004). */
#define FIRMWARE_BANDGAP_CONFIRM_MS 1000u

/**
 * @brief Output period (relay and buzzer), in milliseconds. A 4 Hz buzzer has a 250 ms period:
 * the output must run at least 4 times per period, or the pattern is aliased (REQ-HMI-003).
 */
#define FIRMWARE_OUTPUT_PERIOD_MS 25u

/** @brief Output steps in one second: 1000 ms / FIRMWARE_OUTPUT_PERIOD_MS. */
#define FIRMWARE_OUTPUT_STEPS_PER_S 40u

/**
 * @brief Calibration log entries waiting to be written, one per sample (FMEA F47).
 *
 * The end of a refused run queues the most: two CAL_ZERO and the refusal. One
 * more slot covers a cancel queued before they are all written.
 */
#define FIRMWARE_CAL_LOG_MAX 4u

/** @brief Firmware state owned by the caller: one instance for the whole program. */
typedef struct {
    detector_t det;                          /**< Alarm state machine. */
    filter_t filter[FIRMWARE_CHANNELS];      /**< One filter (median of 3, average of 8) per channel. */
    diag_t diag[FIRMWARE_CHANNELS];          /**< One diagnostic per channel. */
    calib_t calib[FIRMWARE_CHANNELS];        /**< One calibration per channel. */
    uint32_t warmup_end_ms;                  /**< Time at which WARMUP ends; moved by the extension, or to its early end (REQ-ALM-007). */
    bool warmup_extended;                    /**< The warm-up was extended once by FIRMWARE_WARMUP_EXTRA_MS (REQ-ALM-007). */
    uint32_t bandgap_from_ms;                /**< Time of the last bandgap measurement, or of the start (REQ-SAF-004). */
    uint32_t bandgap_wait_ms;                /**< Wait from bandgap_from_ms to the next measurement: 2 s, 1 s or 60 s (REQ-SAF-004). */
    bool bandgap_suspect;                    /**< The last bandgap measurement was bad: the next one, 1 s later, confirms the fault (REQ-SAF-004). */
    bool bandgap_logged;                     /**< An out-of-tolerance bandgap value was logged since boot: log it once only (REQ-LOG-003). */
    bool channel_faulty[FIRMWARE_CHANNELS];  /**< Fault state of each channel at the last sample, to log each change once. */
    button_t button_db;                      /**< Debounce of the push button (REQ-HMI-007). */
    hmi_press_t button_press;                /**< Press classification of the push button. */
    button_t touch_db;                       /**< Debounce of the touch sensor (REQ-HMI-007). */
    hmi_press_t touch_press;                 /**< Press classification of the touch sensor. */
    hmi_silence_t silence;                   /**< Buzzer silence granted by a short press. */
    bool reset_pending;                      /**< A long press asked for the ALARM_2 reset, for the next sample. */
    bool maint_pending;                      /**< A touch of 3 s asked for MAINTENANCE, for the next sample. */
    uint32_t maint_start_ms;                 /**< Start of MAINTENANCE: its 10-minute limit counts from here. */
    gg_conc_t maint_peak[FIRMWARE_CHANNELS]; /**< Highest valid reading of each channel since MAINTENANCE was entered from NORMAL (REQ-LOG-001). */
    gg_conc_t maint_peak_logged[FIRMWARE_CHANNELS]; /**< Peaks fixed when MAINTENANCE ends or goes into FAULT, logged one per sample (REQ-LOG-001). */
    uint8_t maint_peak_next;                 /**< Next channel whose peak is to be logged, one per sample; FIRMWARE_CHANNELS when none. */
    bool test_running;                       /**< The functional test is running (REQ-HMI-006). */
    uint32_t test_start_ms;                  /**< The six test steps are timed from here. */
    detector_fault_code_t pending_fault;     /**< System fault to give the detector at the next sample. */
    gg_conc_t last_conc;                     /**< Concentration of the last sample, for the display (REQ-HMI-001). */
    uint16_t last_raw[FIRMWARE_CHANNELS];    /**< Raw ADC value of each gas channel at the last sample, 0 if the read failed (REQ-LOG-005). */
    uint16_t temp_raw;                       /**< Raw ADC value of the temperature input at the last sample (REQ-FUN-004). */
    bool temp_valid;                         /**< The last temperature reading worked and is in its valid range. */
    config_t config;                         /**< Configuration loaded at boot, shown by the `cfg` command (REQ-LOG-006). */
    config_source_t config_source;           /**< Where it was loaded from: copy A, copy B or the defaults. */
    uint16_t filtered_raw[FIRMWARE_CHANNELS]; /**< Filtered raw value of each channel at its last in-range reading (REQ-FUN-007). */
    zerowatch_t zero_watch[FIRMWARE_CHANNELS]; /**< One zero offset watch per channel (REQ-FUN-007). */
    bool recal;                              /**< A ZERO_LOW was logged since boot: the display shows RECAL (REQ-HMI-011). */
    hmi_combo_t combo;                       /**< Calibration gesture: button and touch held together (REQ-CAL-001). */
    zerocal_t cal;                           /**< On-board zero calibration (REQ-CAL-002 .. REQ-CAL-005). */
    bool cal_start_pending;                  /**< The gesture asked for a calibration, for the next sample (REQ-CAL-001). */
    bool cal_accept_pending;                 /**< A long press during the decision asked to store the offsets, for the next sample (REQ-CAL-005). */
    uint32_t cal_accept_ms;                  /**< Time of that long press: the 10 min are checked against it. */
    eventlog_entry_t cal_log[FIRMWARE_CAL_LOG_MAX]; /**< Calibration entries waiting to be written, oldest first. */
    uint8_t cal_log_count;                   /**< Entries in cal_log. */
    uint32_t start_ms;                       /**< Time of the start: the start counter is cleared 60 s after the warm-up (REQ-SAF-011). */
    bool start_count_cleared;                /**< The start counter was cleared during this run. */
} firmware_t;

/**
 * @brief Boot: count the start, log the reset cause, load the configuration, start the detector.
 *
 * The fourth start in a row without 60 s of running past the warm-up enters FAULT (RESET_LOOP)
 * at the first sample, and so does every following start until the counter is
 * cleared. Each start logs its reset, its configuration source and, in a loop,
 * the RESET_LOOP fault (REQ-SAF-011).
 *
 * @param fw         Firmware state. Must not be NULL.
 * @param cause      Reset cause read from the hardware.
 * @param now_ms     Current time, the start of the warm-up.
 * @return GG_OK, GG_ERR_NULL, or the first error of a driver or service.
 * @req REQ-SAF-006 REQ-CFG-002 REQ-SAF-011
 */
gg_status_t firmware_boot(firmware_t *fw, hal_reset_cause_t cause, uint32_t now_ms);

/**
 * @brief One sampling step: read, filter, correct and select the channels, then run the detector.
 *
 * At the end of MAINTENANCE, the highest reading of each channel during it is
 * logged (PEAK), as the record of the periodic gas test.
 * A calibration is started, cancelled, ended or stored here, and its log
 * entries are written one per sample (REQ-CAL-001 .. REQ-CAL-005).
 *
 * @param fw      Firmware state. Must not be NULL.
 * @param now_ms  Current time.
 * @return GG_OK, GG_ERR_NULL, or the first error of a service. A channel that cannot be read
 *         is reported to the detector as a fault. A corrupted calibration state is not an
 *         error here: the run is dropped and the detector enters FAULT (DET_FAULT_INTERNAL)
 *         at the next sample, unless a cancel cause (REQ-CAL-003) is present: then the run is
 *         only cancelled.
 * @req REQ-ALM-001 REQ-SAF-007 REQ-LOG-001 REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005
 */
gg_status_t firmware_sample(firmware_t *fw, uint32_t now_ms);

/**
 * @brief Operator inputs: debounce the button and the touch sensor, act on their presses.
 *
 * A short press silences an alarm; a long press in ALARM_2 asks for the reset,
 * in NORMAL it starts the functional test, or stores the offsets during the
 * decision of a calibration; a touch of 3 s in NORMAL asks for MAINTENANCE.
 * Button and touch held together for 5 s in NORMAL ask for a calibration, and
 * while both are held neither long press acts. The requests take effect at the
 * next sample.
 *
 * @param fw         Firmware state. Must not be NULL.
 * @param now_ms     Current time.
 * @param button_raw Raw level of the push button: true when the pin reads high, which is pressed (active high module).
 * @param touch_raw  Raw level of the touch sensor: true when touched.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-HMI-004 REQ-HMI-005 REQ-HMI-006 REQ-HMI-007 REQ-HMI-008 REQ-CAL-001 REQ-CAL-005
 */
gg_status_t firmware_inputs(firmware_t *fw, uint32_t now_ms, bool button_raw, bool touch_raw);

/**
 * @brief Drive the outputs from the detector state, the silence and the functional test.
 * @param fw      Firmware state. Must not be NULL.
 * @param now_ms  Current time, for the buzzer patterns.
 * @return GG_OK, GG_ERR_NULL, or the GPIO error.
 * @req REQ-SAF-001 REQ-HMI-003 REQ-HMI-006
 */
gg_status_t firmware_output(const firmware_t *fw, uint32_t now_ms);

/**
 * @brief Health checks, called once a second: stack watermark (REQ-SAF-009) and bandgap (REQ-SAF-004).
 *
 * A stack below FIRMWARE_STACK_MIN_FREE latches a fault at the next sample. The
 * bandgap is measured 2 s after the start, then every 60 s; a measurement that
 * fails or is out of tolerance is measured again 1 s later, and two bad ones in a
 * row latch the fault at the next sample. A failed measurement is not returned as
 * an error: the fault is the answer, and the watchdog keeps running. The first bad
 * bandgap measurement since boot is written to the event log, confirmed or not; a
 * failed write is ignored, so it never delays the fault. The start counter is cleared
 * 60 s after the end of the warm-up (REQ-SAF-011).
 *
 * @param fw      Firmware state. Must not be NULL.
 * @param now_ms  Current time.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-SAF-004 REQ-SAF-009 REQ-LOG-003 REQ-SAF-011
 */
// DEV-05: service/driver/app API, called by app/, main.c and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t firmware_health(firmware_t *fw, uint32_t now_ms);

/**
 * @brief Report the end of a scheduler cycle: log an overrun, raise FAULT after three.
 * @param fw       Firmware state. Must not be NULL.
 * @param overrun  True if this cycle took longer than 100 ms (REQ-SAF-008).
 * @param fault    True if three overruns came in a row: FAULT at the next sample (REQ-SAF-008).
 * @param now_ms   Current time.
 * @return GG_OK, GG_ERR_NULL, or the event log error.
 * @req REQ-SAF-008
 */
gg_status_t firmware_report_timing(firmware_t *fw, bool overrun, bool fault, uint32_t now_ms);

/**
 * @brief Fill the snapshot of the `status` command: state, concentration, raw inputs.
 * @param fw   Firmware state. Must not be NULL.
 * @param out  Receives the snapshot. Must not be NULL.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-LOG-005
 */
// DEV-05: app API, called by main.c only (outside the lint scope) and the tests
// cppcheck-suppress misra-c2012-8.7
gg_status_t firmware_status(const firmware_t *fw, cli_status_t *out);

/**
 * @brief Fill the answer of the `cfg` command: the configuration in use and its source.
 * @param fw   Firmware state, after firmware_boot(). Must not be NULL.
 * @param out  Receives the configuration. Must not be NULL.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-LOG-006
 */
// DEV-05: app API, called by main.c only (outside the lint scope) and the tests
// cppcheck-suppress misra-c2012-8.7
gg_status_t firmware_config(const firmware_t *fw, cli_config_t *out);

/**
 * @brief Current detector state.
 * @param fw  Firmware state.
 * @return The state, or DET_STATE_FAULT if fw is NULL.
 * @req REQ-ALM-001
 */
detector_state_t firmware_state(const firmware_t *fw);

/**
 * @brief Log that the display did not answer at boot (REQ-HMI-001). The detector runs without it.
 * @param fw       Firmware state. Must not be NULL.
 * @param present  True if the display answered.
 * @param now_ms   Current time.
 * @return GG_OK, GG_ERR_NULL, or the event log error.
 * @req REQ-HMI-001 REQ-SAF-006
 */
// DEV-05: application API, called by main.c and tests; cppcheck sees one caller
// cppcheck-suppress misra-c2012-8.7
gg_status_t firmware_report_display(const firmware_t *fw, bool present, uint32_t now_ms);

/**
 * @brief Concentration of the last sample, in 0.1 %LEL (REQ-HMI-001).
 * @param fw  Firmware state.
 * @return The concentration, or 0 if fw is NULL.
 * @req REQ-HMI-001
 */
// DEV-05: service/driver/app API, called by app/, main.c and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_conc_t firmware_concentration(const firmware_t *fw);

/**
 * @brief Whether the warm-up is in its 60 s extension (the display shows it).
 * @param fw  Firmware state.
 * @return True while the detector is in WARMUP after an extension; false if fw is NULL.
 * @req REQ-ALM-007
 */
// DEV-05: service/driver/app API, called by app/, main.c and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
bool firmware_warmup_extended(const firmware_t *fw);

/**
 * @brief Whether a zero offset is out of date (the display shows RECAL).
 * @param fw  Firmware state.
 * @return True once a ZERO_LOW was logged since boot; false if fw is NULL.
 * @req REQ-HMI-011 REQ-FUN-007
 */
// DEV-05: service/driver/app API, called by app/, main.c and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
bool firmware_recal(const firmware_t *fw);

/**
 * @brief What the display shows of the calibration: phase, hours left, old and new offsets.
 * @param fw      Firmware state. Must not be NULL.
 * @param now_ms  Current time, for the hours left.
 * @param view    Receives the view. Must not be NULL.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-CAL-002 REQ-CAL-005
 */
// DEV-05: app API, called by main.c only (outside the lint scope) and the tests
// cppcheck-suppress misra-c2012-8.7
gg_status_t firmware_cal_view(const firmware_t *fw, uint32_t now_ms, zerocal_view_t *view);

/**
 * @brief Whether the functional test is running (the display shows TEST).
 * @param fw  Firmware state.
 * @return True while the test runs; false if fw is NULL.
 * @req REQ-HMI-006
 */
// DEV-05: service/driver/app API, called by app/, main.c and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
bool firmware_test_running(const firmware_t *fw);

/**
 * @brief Whether the relay coil should be energised now.
 * @param fw         Firmware state. Must not be NULL.
 * @param energised  Receives the decision. Must not be NULL.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-SAF-001
 */
// DEV-05: service/driver/app API, called by app/, main.c and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t firmware_relay_energised(const firmware_t *fw, bool *energised);

#endif /* FIRMWARE_H */
