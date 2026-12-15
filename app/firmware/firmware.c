/**
 * @file firmware.c
 * @brief Firmware application layer: the chain from the sensors to the outputs.
 *
 * How it works
 * ------------
 * Boot logs the reset cause, loads the configuration (and logs it when the
 * defaults are used), then starts the detector with its thresholds and the
 * warm-up timer. Each sampling step reads both gas channels. A channel that
 * cannot be read, or that the diagnostic marks as faulty, is invalid. A reading
 * at the rails is never used. Every in-range reading goes through the filter
 * (median of 3, then moving average of 8), even on a channel the diagnostic
 * leaves out; only valid channels go on to the calibration and the maximum,
 * which is the detector input (REQ-FUN-005). No valid channel is a fault; when every channel is only stuck
 * (calm air) that fault ends by itself as soon as a channel moves again. Every change of mode and every new
 * fault is written to the event log. During MAINTENANCE the highest reading of
 * each channel is kept; it is logged when MAINTENANCE ends, as the record of the
 * periodic gas test.
 *
 * At the end of the warm-up, gas between AL1 and AL2 is most likely a sensor
 * still cold after days unpowered: the warm-up is extended once by 60 s, and it
 * ends earlier as soon as the gas falls below AL1 or reaches AL2 (REQ-ALM-007).
 *
 * A start counter in EEPROM counts the starts that did not run 60 s past the warm-up.
 * From the fourth one on, each start enters FAULT at once and logs it, after its
 * reset and configuration entries (REQ-SAF-011).
 *
 * The operator inputs are debounced and classified in firmware_inputs(). The
 * requests they make (ALARM_2 reset, maintenance) reach the detector at the next
 * sample, so the detector stays the only place that changes the state. The
 * output step drives the relay from the detector, and the buzzer from the
 * state and the silence; the functional test can only release the relay, never
 * energise it, so a real alarm is never hidden by a test.
 *
 * The zero calibration runs beside the detection and never changes it. Button
 * and touch held for 5 s in NORMAL start it; every sample gives it the filtered
 * values. Any state but NORMAL cancels it, except the FAULT whose only cause is
 * stuck channels (calm air, ADR-9); so does a channel out for a real fault. After
 * 72 h the result is offered for 10 min, and a long press stores it in the
 * configuration, puts the new offsets in use and clears RECAL. Its log entries
 * wait in a small queue and are written one per sample (FMEA F47).
 *
 * @req REQ-SAF-006 REQ-SAF-007 REQ-SAF-008 REQ-SAF-009 REQ-ALM-001 REQ-ALM-007 REQ-SAF-001
 * @req REQ-HMI-004 REQ-HMI-005 REQ-HMI-006 REQ-HMI-007 REQ-HMI-008 REQ-HMI-009 REQ-HMI-010
 * @req REQ-CAL-001 REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app/channel_select/channel_select.h"
#include "app/firmware/firmware.h"
#include "app/hmi/hmi.h"
#include "common/gg_types/gg_types.h"
#include "drivers/buzzer/buzzer.h"
#include "drivers/button/button.h"
#include "drivers/relay/relay.h"
#include "hal/adc/adc.h"
#include "hal/eeprom/eeprom.h"
#include "hal/stack/stack.h"
#include "services/config/config.h"
#include "services/eventlog/eventlog.h"

/* Temperature compensation: the input on A3 is read and checked, but the
 * coefficient is zero (REQ-FUN-004), so the correction does not move the
 * reading. Measured on the bench over two days (2026-11-15 to 17, 16 to 19 degC):
 * the gas readings moved with the time of day, not with the temperature, so no
 * coefficient could be fitted (test report). The reference and the coefficient
 * must be set together: the reference is the raw temperature of the gas zero
 * (about 512 at 25 degC), and a coefficient with a reference of 0 would shift
 * every reading (FMEA F48). */
#define FIRMWARE_TEMP_REF_RAW 0u
#define FIRMWARE_TEMP_COEF_Q8 0

/** @brief Result of one reading of the gas channels. */
typedef struct {
    gg_conc_t conc[FIRMWARE_CHANNELS];  /**< Concentration of each channel, 0 when invalid. */
    bool valid[FIRMWARE_CHANNELS];      /**< Validity of each channel. */
    gg_conc_t max_conc;  /**< Maximum concentration of the valid channels. */
    bool any_valid;      /**< True when at least one channel is valid. */
    bool all_stuck_only; /**< Every channel has a stuck fault and no other one (REQ-SAF-003). */
    bool zero_usable[FIRMWARE_CHANNELS]; /**< The reading is clean-air data for the zero watch: read, in range, no range fault (REQ-FUN-007). */
} firmware_gas_t;

/** @brief Bytes of the start counter in EEPROM: the count, then its complement (REQ-SAF-011). */
#define FIRMWARE_START_COUNT_BYTES 2u
/** @brief The counter stops at this value, so a long reset loop stops writing the EEPROM. */
#define FIRMWARE_START_COUNT_MAX 255u

/**
 * @brief Count this start in EEPROM and return the number of starts in a row.
 *
 * A counter whose complement byte does not match reads as 0, so a corrupted or
 * erased EEPROM never raises the reset-loop fault on its own.
 *
 * @param out_count  Receives the count, this start included, 1 .. FIRMWARE_START_COUNT_MAX.
 * @return GG_OK, or the EEPROM error.
 * @req REQ-SAF-011
 */
static gg_status_t boot_count_start(uint8_t *out_count)
{
    uint8_t bytes[FIRMWARE_START_COUNT_BYTES] = { 0u, 0u };
    uint8_t count = 0u;
    gg_status_t status = hal_eeprom_read(FIRMWARE_ADDR_START_COUNT, bytes, FIRMWARE_START_COUNT_BYTES);

    if (status == GG_OK) {
        uint8_t check = (uint8_t)~bytes[0];

        if (bytes[1] == check) {
            count = bytes[0];
        }
        if (count < FIRMWARE_START_COUNT_MAX) {
            count++;
        }
        bytes[0] = count;
        bytes[1] = (uint8_t)~count;
        status = hal_eeprom_write(FIRMWARE_ADDR_START_COUNT, bytes, FIRMWARE_START_COUNT_BYTES);
    }
    *out_count = count;
    return status;
}

/**
 * @brief ADC input of a gas channel (REQ-FUN-006).
 * @param ch  Channel index.
 * @return The ADC channel that reads it.
 */
static uint8_t adc_of_channel(uint8_t ch)
{
    return (uint8_t)((ch == FIRMWARE_CHANNEL_MQ5) ? FIRMWARE_ADC_MQ5 : FIRMWARE_ADC_MQ2);
}

/**
 * @brief Run the range and stuck diagnostics of one channel on a reading.
 * @param diag    Diagnostic state of the channel.
 * @param sample  Raw value, time and warm-up flag of the reading.
 * @return GG_OK, or the diagnostic error.
 * @req REQ-SAF-002 REQ-SAF-003
 */
static gg_status_t sample_diagnose(diag_t *diag, const diag_stuck_sample_t *sample)
{
    gg_status_t status = diag_check_range(diag, sample->raw);

    if (status == GG_OK) {
        /* Frozen value outside warm-up: the stuck check sets a channel fault after 10 minutes (REQ-SAF-003). */
        status = diag_check_stuck(diag, sample);
    }
    return status;
}

/**
 * @brief Filter and convert one usable reading.
 * @param fw     Firmware state.
 * @param ch     Channel index.
 * @param raw    Raw ADC value.
 * @param conc   Receives the concentration.
 * @return GG_OK, or the filter or calibration error.
 * @req REQ-FUN-002 REQ-FUN-003 REQ-FUN-004
 */
static gg_status_t sample_convert(firmware_t *fw, uint8_t ch, uint16_t raw, gg_conc_t *conc)
{
    calib_reading_t reading;
    uint16_t corrected = 0u;
    gg_status_t status = filter_push(&fw->filter[ch], raw);

    reading.raw = 0u;
    reading.temp_raw = fw->temp_raw;
    reading.temp_valid = fw->temp_valid;
    if (status == GG_OK) {
        status = filter_value(&fw->filter[ch], &reading.raw);
    }
    if (status == GG_OK) {
        fw->filtered_raw[ch] = reading.raw;   /* For the zero offset watch (REQ-FUN-007). */
        status = calib_temp_correct(&fw->calib[ch], &reading, &corrected);
    }
    if (status == GG_OK) {
        status = calib_to_lel(&fw->calib[ch], corrected, conc);
    }
    return status;
}

/**
 * @brief Read the temperature input and check it is in its valid range (REQ-FUN-004).
 *
 * A failed read or a value out of range makes it invalid, and an invalid
 * temperature leaves the gas reading uncorrected. It is never a gas fault.
 *
 * @param fw  Firmware state.
 * @req REQ-FUN-004
 */
static void sample_temperature(firmware_t *fw)
{
    uint16_t raw = 0u;
    gg_status_t status = hal_adc_read(FIRMWARE_ADC_TEMP, &raw);

    fw->temp_raw = raw;
    fw->temp_valid = (status == GG_OK) && (raw >= FIRMWARE_TEMP_RAW_MIN) && (raw <= FIRMWARE_TEMP_RAW_MAX);
}

/**
 * @brief Read, check and convert one gas channel.
 *
 * Any failure (ADC error, out-of-range value, diagnostic fault) makes the channel
 * invalid; the caller then leaves it out of the maximum.
 *
 * Only an in-range reading is pushed into the filter, and the filter is never
 * restarted here: a read error or a reading at the rails is simply left out.
 * A channel left out by the diagnostic (stuck, or range recovery) keeps
 * feeding its filter, so it always comes back with a full median history.
 *
 * @param ch      Channel index.
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param conc    Receives the concentration when the channel is valid.
 * @param valid   Receives true when the channel can be used.
 * @return True when the read worked and is inside the rails (a clean read).
 * @req REQ-SAF-002 REQ-SAF-003 REQ-FUN-002
 */
static bool sample_channel(uint8_t ch, firmware_t *fw, uint32_t now_ms, gg_conc_t *conc, bool *valid)
{
    uint16_t raw = 0u;
    bool faulty = true;
    bool out_of_range = true;
    gg_status_t status = hal_adc_read(adc_of_channel(ch), &raw);

    fw->last_raw[ch] = raw;
    *conc = 0;
    *valid = false;
    if (status == GG_OK) {
        /* A reading at the rails is never used, even before the diagnostic sets
         * the channel fault after DIAG_RANGE_SAMPLES: a shorted input would read as
         * a high concentration and raise a latched alarm first (F02). */
        diag_stuck_sample_t sample;

        out_of_range = (raw <= DIAG_OPEN_MAX) || (raw >= DIAG_SHORT_MIN);
        sample.raw = raw;
        sample.now_ms = now_ms;
        sample.in_warmup = (now_ms < fw->warmup_end_ms);
        status = sample_diagnose(&fw->diag[ch], &sample);
    } else {
        /* A failed read counts towards a channel fault like a rail reading, so a
         * channel that never reads is set faulty and logged (REQ-SAF-002). The
         * read stays a failure: the channel is out and it is never calm air. */
        (void)diag_read_failed(&fw->diag[ch]);   /* Fails only on a NULL pointer. */
    }
    if (status == GG_OK) {
        status = diag_is_faulty(&fw->diag[ch], &faulty);
    }
    if ((status == GG_OK) && !out_of_range) {
        /* An in-range reading always feeds the filter, even while the diagnostic
         * keeps the channel out (stuck, or range recovery): it is a real reading.
         * So when the channel comes back, the median of 3 already has a history
         * and a single wild sample at that moment is still removed (FMEA F16). */
        bool converted = (sample_convert(fw, ch, raw, conc) == GG_OK);

        *valid = converted && !faulty;
        if (!*valid) {
            *conc = 0;
        }
    }
    /* A read error or a reading at the rails is not pushed and does not restart
     * the filter: after a restart the next reading would pass on alone, and a
     * bouncing contact (rail, then a wild value) could latch ALARM_2 (FMEA F16).
     * A real range fault keeps the channel out for DIAG_RECOVER_SAMPLES in-range
     * readings, which refill the filter before it is used again. */
    return (status == GG_OK) && !out_of_range;
}

/**
 * @brief Log the reset cause, then load the configuration and log it unless copy A was used.
 * @param cfg    Receives the configuration.
 * @param source Receives where it was loaded from (kept for the `cfg` command, REQ-LOG-006).
 * @param cause  Reset cause.
 * @param now_ms Current time.
 * @return The first error, or GG_OK.
 */
static gg_status_t boot_load_config(config_t *cfg, config_source_t *source, hal_reset_cause_t cause,
                                    uint32_t now_ms)
{
    gg_status_t status = GG_OK;
    eventlog_entry_t reset_event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_RESET, (uint16_t)cause };

    status = eventlog_append(&reset_event);
    if (status == GG_OK) {
        status = config_load(cfg, source);
    }
    /* Logged whenever the primary copy was not the one used: copy B or the defaults (SC-11, SC-12). */
    if ((status == GG_OK) && (*source != CONFIG_SRC_COPY_A)) {
        eventlog_entry_t config_event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_CONFIG, (uint16_t)*source };

        status = eventlog_append(&config_event);
    }
    return status;
}

/**
 * @brief Start the detector with the stored thresholds and set the end of the warm-up.
 * @param fw      Firmware state.
 * @param cfg     Configuration in use.
 * @param now_ms  Start of the warm-up.
 * @return GG_OK or the detector error.
 */
static gg_status_t boot_start_detector(firmware_t *fw, const config_t *cfg, uint32_t now_ms)
{
    detector_thresholds_t thresholds;
    gg_status_t status;

    thresholds.al1 = cfg->al1;
    thresholds.al2 = cfg->al2;
    thresholds.hysteresis = cfg->hysteresis;
    status = detector_init(&fw->det, &thresholds);
    if (status == GG_OK) {
        fw->warmup_end_ms = now_ms + ((uint32_t)cfg->warmup_s * FIRMWARE_MS_PER_S);
        fw->warmup_extended = false;
    }
    return status;
}

/**
 * @brief Put the zero offset of the configuration in use on one channel, with its compiled-in gain.
 * @param fw  Firmware state, with its configuration.
 * @param ch  Channel index.
 * @return GG_OK, or the calibration error.
 * @req REQ-FUN-003
 */
static gg_status_t channel_calib_init(firmware_t *fw, uint8_t ch)
{
    /* With the gain CALIB_GAIN_ONE, one raw LSB above the zero is 0.1 %LEL; only
     * the simulation potentiometer has another gain. */
    static const uint16_t k_gain_q8[FIRMWARE_CHANNELS] = {
        [FIRMWARE_CHANNEL_MQ5] = FIRMWARE_GAIN_Q8_MQ5,
        [FIRMWARE_CHANNEL_MQ2] = FIRMWARE_GAIN_Q8_MQ2
    };
    calib_config_t calib_cfg;

    calib_cfg.temp_ref_raw = FIRMWARE_TEMP_REF_RAW;
    calib_cfg.temp_coef_q8 = FIRMWARE_TEMP_COEF_Q8;
    calib_cfg.zero_raw = fw->config.zero_raw[ch];
    calib_cfg.gain_q8 = k_gain_q8[ch];
    return calib_init(&fw->calib[ch], &calib_cfg);
}

/**
 * @brief Initialise the filter, the diagnostic and the calibration of each channel.
 *
 * The zero offsets come from the configuration loaded just before (fw->config),
 * the gains are compiled in.
 *
 * @param fw  Firmware state, with its configuration loaded.
 * @return The first error, or GG_OK.
 * @req REQ-FUN-003
 */
static gg_status_t boot_init_channels(firmware_t *fw)
{
    gg_status_t status = GG_OK;
    uint8_t ch;

    for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
        fw->channel_faulty[ch] = false;
        fw->last_raw[ch] = 0u;
        fw->filtered_raw[ch] = 0u;
    }
    fw->recal = false;
    fw->temp_raw = 0u;
    fw->temp_valid = false;

    for (ch = 0u; (status == GG_OK) && (ch < FIRMWARE_CHANNELS); ch++) {
        status = filter_init(&fw->filter[ch]);
        if (status == GG_OK) {
            status = diag_init(&fw->diag[ch]);
        }
        if (status == GG_OK) {
            status = channel_calib_init(fw, ch);
        }
        if (status == GG_OK) {
            status = zerowatch_init(&fw->zero_watch[ch]);
        }
    }
    return status;
}

/**
 * @brief Start a new peak record when MAINTENANCE starts (REQ-LOG-001).
 * @param fw  Firmware state.
 */
static void maint_peak_clear(firmware_t *fw)
{
    uint8_t ch;

    for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
        fw->maint_peak[ch] = 0;
    }
}

/**
 * @brief Fix the peaks of the MAINTENANCE that just ended and queue them for the log (REQ-LOG-001).
 *
 * The log reads this copy, so a new MAINTENANCE that clears the running peaks
 * before the queue is done cannot change what is logged.
 *
 * @param fw  Firmware state.
 */
static void maint_peak_queue(firmware_t *fw)
{
    uint8_t ch;

    for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
        fw->maint_peak_logged[ch] = fw->maint_peak[ch];
    }
    fw->maint_peak_next = 0u;
}

/**
 * @brief Initialise the operator inputs: debounce, press tracking, silence, pending requests.
 * @param fw  Firmware state.
 * @return The first error, or GG_OK.
 */
static gg_status_t boot_init_inputs(firmware_t *fw)
{
    gg_status_t status = button_init(&fw->button_db);

    if (status == GG_OK) {
        status = button_init(&fw->touch_db);
    }
    if (status == GG_OK) {
        status = hmi_press_init(&fw->button_press);
    }
    if (status == GG_OK) {
        status = hmi_press_init(&fw->touch_press);
    }
    if (status == GG_OK) {
        status = hmi_silence_init(&fw->silence);
    }
    if (status == GG_OK) {
        status = hmi_combo_init(&fw->combo);
    }
    if (status == GG_OK) {
        /* A reset ends any calibration: it starts again from IDLE (REQ-CAL-003). */
        status = zerocal_init(&fw->cal);
    }
    fw->cal_start_pending = false;
    fw->cal_accept_pending = false;
    fw->cal_accept_ms = 0u;
    fw->cal_log_count = 0u;
    fw->reset_pending = false;
    fw->maint_pending = false;
    fw->maint_start_ms = 0u;
    maint_peak_clear(fw);
    maint_peak_queue(fw);                     /* The logged copy starts at 0 too, */
    fw->maint_peak_next = FIRMWARE_CHANNELS;  /* with nothing to log. */
    fw->test_running = false;
    fw->test_start_ms = 0u;
    fw->pending_fault = DET_FAULT_NONE;
    fw->last_conc = 0;
    fw->bandgap_suspect = false;
    fw->bandgap_logged = false;
    return status;
}

/**
 * @brief Read the gas channels and select the maximum of the valid ones.
 * @param fw   Firmware state.
 * @param gas  Receives the selection.
 * @return The status of the selection.
 */
static gg_status_t sample_gas(firmware_t *fw, uint32_t now_ms, firmware_gas_t *gas)
{
    uint8_t ch;

    gas->max_conc = 0;
    gas->any_valid = false;
    gas->all_stuck_only = true;
    for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
        bool stuck_only = false;
        bool clean_read = sample_channel(ch, fw, now_ms, &gas->conc[ch], &gas->valid[ch]);
        /* Fails only on a NULL pointer; the default then counts as a real fault. */
        (void)diag_stuck_only(&fw->diag[ch], &stuck_only);
        /* A failed read or a reading at the rails is a real fault, never calm air (REQ-SAF-007). */
        gas->all_stuck_only = gas->all_stuck_only && stuck_only && clean_read;
        /* Clean-air data for the zero watch: a valid channel, or one out only because it
         * is stuck (a frozen value is still a real reading, ADR-9). */
        gas->zero_usable[ch] = clean_read && (gas->valid[ch] || stuck_only);
    }
    return channel_select_max(gas->conc, gas->valid, FIRMWARE_CHANNELS, &gas->max_conc, &gas->any_valid);
}

/**
 * @brief Fill the detector input of one sample, and clear the requests it carries.
 *
 * A maintenance request and a system fault are given once; the next sample starts
 * without them. A reset request is given once too.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param gas     Selection of this sample.
 * @param in      Receives the input.
 */
static void sample_fill_input(firmware_t *fw, uint32_t now_ms, const firmware_gas_t *gas, detector_input_t *in)
{
    bool maint_time_over = (now_ms - fw->maint_start_ms) >= FIRMWARE_MAINT_MAX_MS;

    in->conc = gas->max_conc;
    /* No valid channel: a FAULT that ends by itself when all are only stuck (calm air),
     * a latched one otherwise (REQ-SAF-007). */
    in->fault = !gas->any_valid && !gas->all_stuck_only;
    in->fault_stuck = !gas->any_valid && gas->all_stuck_only;
    in->reset_requested = fw->reset_pending;
    in->maint_requested = fw->maint_pending;
    in->maint_expired = (firmware_state(fw) == DET_STATE_MAINTENANCE) && maint_time_over;
    in->system_fault = fw->pending_fault;
    fw->reset_pending = false;
    fw->maint_pending = false;
    fw->pending_fault = DET_FAULT_NONE;
}

/**
 * @brief Log each change of the fault state of a channel since the last sample (REQ-SAF-002, REQ-SAF-003).
 *
 * A channel that becomes faulty is logged (CHANNEL), and one that comes back
 * into service is logged (RECOVERED). Each change is logged once.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @return The first error, or GG_OK.
 */
static gg_status_t sample_report_channels(firmware_t *fw, uint32_t now_ms)
{
    gg_status_t status = GG_OK;
    uint8_t ch;

    for (ch = 0u; (status == GG_OK) && (ch < FIRMWARE_CHANNELS); ch++) {
        bool faulty = false;

        status = diag_is_faulty(&fw->diag[ch], &faulty);
        if ((status == GG_OK) && (faulty != fw->channel_faulty[ch])) {
            eventlog_code_t code = EVENTLOG_CHANNEL_RECOVERED;
            eventlog_entry_t event;

            if (faulty) {
                code = EVENTLOG_CHANNEL_FAULT;
            }
            event.uptime_s = now_ms / FIRMWARE_MS_PER_S;
            event.code = code;
            event.arg = (uint16_t)ch;
            status = eventlog_append(&event);
        }
        if (status == GG_OK) {
            fw->channel_faulty[ch] = faulty;
        }
    }
    return status;
}

/**
 * @brief Watch each zero offset; log ZERO_LOW and set RECAL when one is out of date (REQ-FUN-007).
 *
 * The warm-up does not count: the preheat readings are not clean air (ADR-12).
 * At most one ZERO_LOW is written per sample, so two channels reaching their
 * hour together are logged in two samples (EEPROM time, FMEA F47): the watches
 * after the one that logged are stepped on the next sample, which only delays
 * them by 100 ms. A failed write is ignored on purpose, as for a PEAK: the
 * record is lost, never the protection (F44, F47). Nothing in the detection
 * changes.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param gas     Selection of this sample.
 * @return The first error, or GG_OK.
 * @req REQ-FUN-007 REQ-HMI-011
 */
static gg_status_t sample_zero_watch(firmware_t *fw, uint32_t now_ms, const firmware_gas_t *gas)
{
    gg_status_t status = GG_OK;
    bool logged = false;
    uint8_t ch;

    for (ch = 0u; (status == GG_OK) && (ch < FIRMWARE_CHANNELS) && !logged; ch++) {
        zerowatch_sample_t sample;
        bool event = false;
        uint16_t lowest = 0u;

        sample.filtered_raw = fw->filtered_raw[ch];
        sample.zero_raw = fw->config.zero_raw[ch];
        /* The state, not the time: an absolute time compare would be wrong after the
         * 49-day wrap of the millisecond timer. */
        sample.usable = gas->zero_usable[ch] && (firmware_state(fw) != DET_STATE_WARMUP);
        sample.now_ms = now_ms;
        status = zerowatch_step(&fw->zero_watch[ch], &sample, &event, &lowest);
        if ((status == GG_OK) && event) {
            eventlog_entry_t entry;

            entry.uptime_s = now_ms / FIRMWARE_MS_PER_S;
            entry.code = EVENTLOG_ZERO_LOW;
            entry.arg = (uint16_t)(((uint16_t)ch << EVENTLOG_PEAK_CHANNEL_SHIFT) |
                                   (uint16_t)(lowest & EVENTLOG_PEAK_VALUE_MASK));
            /* A failed write must not stop the sample (watchdog reset, F47). */
            (void)eventlog_append(&entry);
            fw->recal = true;
            logged = true;
        }
    }
    return status;
}

/**
 * @brief Keep the highest reading of each channel during MAINTENANCE (REQ-LOG-001).
 *
 * The peaks restart from 0 when MAINTENANCE starts from NORMAL, not when the
 * touch asks for it: a touch in the samples right after an end would wipe the
 * peaks still waiting to be logged. The sample that ends MAINTENANCE still
 * counts. When it ends, the peaks are fixed and queued for the log. A stuck-only
 * FAULT inside MAINTENANCE queues the peaks so far, and the final exit queues
 * them again with the later readings.
 *
 * @param fw      Firmware state.
 * @param gas     Selection of this sample.
 * @param before  State before this sample: MAINTENANCE tracks and queues, NORMAL into
 *                MAINTENANCE clears, any other state does nothing.
 */
static void maint_peak_track(firmware_t *fw, const firmware_gas_t *gas, detector_state_t before)
{
    bool in_maintenance = (firmware_state(fw) == DET_STATE_MAINTENANCE);

    if (before == DET_STATE_MAINTENANCE) {
        uint8_t ch;

        for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
            if (gas->valid[ch] && (gas->conc[ch] > fw->maint_peak[ch])) {
                fw->maint_peak[ch] = gas->conc[ch];
            }
        }
        if (!in_maintenance) {
            maint_peak_queue(fw);
        }
    } else if ((before == DET_STATE_NORMAL) && in_maintenance) {
        maint_peak_clear(fw);
    } else {
        /* Outside MAINTENANCE, or back to it after a stuck-only FAULT: the peaks go on. */
    }
}

/**
 * @brief Log the next queued peak: one entry per sample, at most (REQ-LOG-001).
 *
 * One entry per sample keeps the EEPROM time of a sample to one write besides the
 * MODE, FAULT and CHANNEL entries, within the 100 ms cycle in normal use
 * (REQ-SAF-008, FMEA F47). The
 * write error is ignored on purpose: a PEAK entry is a record, and its failure
 * must never stop the sample that drives the relay (FMEA F47, as F44).
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @return true when a PEAK entry was written (or tried) in this sample.
 */
static bool maint_peak_log_next(firmware_t *fw, uint32_t now_ms)
{
    bool written = false;

    if (fw->maint_peak_next < FIRMWARE_CHANNELS) {
        uint8_t ch = fw->maint_peak_next;
        /* The peak starts at 0 and only grows, so it is never negative. */
        uint16_t peak = (uint16_t)fw->maint_peak_logged[ch];
        eventlog_entry_t event;

        if (peak > EVENTLOG_PEAK_VALUE_MASK) {
            peak = EVENTLOG_PEAK_VALUE_MASK;
        }
        event.uptime_s = now_ms / FIRMWARE_MS_PER_S;
        event.code = EVENTLOG_MAINT_PEAK;
        event.arg = (uint16_t)(((uint16_t)ch << EVENTLOG_PEAK_CHANNEL_SHIFT) | peak);
        (void)eventlog_append(&event);
        fw->maint_peak_next++;
        written = true;
    }
    return written;
}

/** @brief What a calibration log entry says: its code and the two parts of its argument. */
typedef struct {
    eventlog_code_t code; /**< EVENTLOG_CAL or EVENTLOG_CAL_ZERO. */
    uint16_t high;        /**< Step (CAL) or channel (CAL_ZERO): top 4 bits of the argument. */
    uint16_t low;         /**< Detail (CAL) or value (CAL_ZERO): low 12 bits of the argument. */
} firmware_cal_entry_t;

/**
 * @brief Queue a calibration log entry; cal_log_next() writes it from the next sample on, one per sample.
 *
 * A full queue drops the entry: it is a record, never a reason to stop the sample.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time, the stamp of the entry.
 * @param what    Code and argument parts.
 * @req REQ-CAL-001 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005 REQ-LOG-001
 */
static void cal_log_push(firmware_t *fw, uint32_t now_ms, const firmware_cal_entry_t *what)
{
    if (fw->cal_log_count < FIRMWARE_CAL_LOG_MAX) {
        eventlog_entry_t *entry = &fw->cal_log[fw->cal_log_count];
        uint32_t arg = what->high;

        arg <<= EVENTLOG_CAL_STEP_SHIFT;
        arg |= (uint32_t)what->low & EVENTLOG_PEAK_VALUE_MASK;
        entry->uptime_s = now_ms / FIRMWARE_MS_PER_S;
        entry->code = what->code;
        entry->arg = (uint16_t)arg;
        fw->cal_log_count++;
    }
}

/**
 * @brief Write the oldest queued calibration entry (FMEA F47).
 *
 * A failed write is ignored, as for a PEAK: the record is lost, never the
 * protection (F44).
 *
 * @param fw  Firmware state.
 * @req REQ-LOG-001 REQ-SAF-008
 */
static void cal_log_next(firmware_t *fw)
{
    if (fw->cal_log_count > 0u) {
        uint8_t i;

        (void)eventlog_append(&fw->cal_log[0]);
        fw->cal_log_count--;
        for (i = 0u; i < fw->cal_log_count; i++) {
            fw->cal_log[i] = fw->cal_log[i + 1u];
        }
    }
}

/**
 * @brief Why a running calibration must be cancelled now, if it must (REQ-CAL-003).
 *
 * Any state but NORMAL cancels it, with that state as the detail, except the
 * FAULT whose only cause is stuck channels: with the MQ sensors that is calm,
 * clean air, the case being measured (ADR-9). A channel out for a real fault
 * (open, short, read errors, range recovery) cancels it too, even while the
 * other channel keeps the detector in NORMAL; a channel only stuck does not.
 *
 * @param fw      Firmware state.
 * @param detail  Receives the detail of the CANCELLED entry when the result is true.
 * @return true when the calibration must be cancelled.
 * @req REQ-CAL-003
 */
static bool cal_cancel_cause(const firmware_t *fw, uint16_t *detail)
{
    detector_state_t state = firmware_state(fw);
    detector_fault_code_t code = DET_FAULT_NONE;
    bool cancel = false;

    /* A failed read of the code leaves DET_FAULT_NONE: a FAULT then cancels (fail-safe). */
    (void)detector_fault_code(&fw->det, &code);
    if ((state != DET_STATE_NORMAL) && !((state == DET_STATE_FAULT) && (code == DET_FAULT_STUCK))) {
        cancel = true;
        *detail = (uint16_t)state;
    } else {
        uint8_t ch;

        for (ch = 0u; (ch < FIRMWARE_CHANNELS) && !cancel; ch++) {
            bool faulty = true;
            bool stuck_only = false;

            /* Both fail only on a NULL pointer; the defaults then cancel (fail-safe). */
            (void)diag_is_faulty(&fw->diag[ch], &faulty);
            (void)diag_stuck_only(&fw->diag[ch], &stuck_only);
            if (faulty && !stuck_only) {
                cancel = true;
                *detail = EVENTLOG_CAL_BY_CHANNEL;
                *detail += ch;
            }
        }
    }
    return cancel;
}

/**
 * @brief Store the accepted offsets, put them in use, clear RECAL (REQ-CAL-005).
 *
 * The new configuration is the one in use with the two new offsets. If the
 * EEPROM write fails, the offsets in use are kept and the failure is logged.
 * An accept that comes after the 10 min is refused by the service: the next
 * step logs the timeout.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time, the stamp of the entry.
 * @req REQ-CAL-005 REQ-CFG-001
 */
static void cal_accept(firmware_t *fw, uint32_t now_ms)
{
    zerocal_zeros_t zeros;

    if (zerocal_accept(&fw->cal, fw->cal_accept_ms, &zeros) == GG_OK) {
        config_t cfg = fw->config;
        firmware_cal_entry_t entry = { .code = EVENTLOG_CAL, .high = EVENTLOG_CAL_STORE_FAILED, .low = 0u };
        uint8_t ch;

        for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
            cfg.zero_raw[ch] = zeros.raw[ch];
        }
        if (config_store(&cfg) == GG_OK) {
            fw->config = cfg;
            fw->config_source = CONFIG_SRC_COPY_A;   /* Copy A now holds what is in use. */
            for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
                /* Both fail only on a NULL pointer or a zero gain, which cannot happen here. */
                (void)channel_calib_init(fw, ch);
                (void)zerowatch_init(&fw->zero_watch[ch]);
            }
            fw->recal = false;
            entry.high = EVENTLOG_CAL_STORED;
        }
        cal_log_push(fw, now_ms, &entry);
    }
}

/**
 * @brief Log the end of a run or of a decision (REQ-CAL-004, REQ-CAL-005).
 *
 * At the end of the run both measured offsets are logged, accepted or not; a
 * refusal adds the first channel that failed a check.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param result  What the step decided.
 * @req REQ-CAL-004 REQ-CAL-005
 */
static void cal_report(firmware_t *fw, uint32_t now_ms, const zerocal_result_t *result)
{
    firmware_cal_entry_t entry = { .code = EVENTLOG_CAL, .high = EVENTLOG_CAL_TIMEOUT, .low = 0u };

    if ((result->event == ZEROCAL_EVENT_READY) || (result->event == ZEROCAL_EVENT_REFUSED)) {
        firmware_cal_entry_t zero = { .code = EVENTLOG_CAL_ZERO, .high = 0u, .low = 0u };
        uint8_t ch;

        for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
            zero.high = ch;
            zero.low = result->measured.raw[ch];
            cal_log_push(fw, now_ms, &zero);
        }
    }
    if (result->event == ZEROCAL_EVENT_REFUSED) {
        entry.high = EVENTLOG_CAL_REFUSED;
        entry.low = result->channel;
        cal_log_push(fw, now_ms, &entry);
    } else if (result->event == ZEROCAL_EVENT_TIMEOUT) {
        cal_log_push(fw, now_ms, &entry);
    } else {
        /* NONE, or READY: the decision starts, nothing more to log. */
    }
}

/**
 * @brief Start the calibration asked for by the gesture, if the detector is still in NORMAL (REQ-CAL-001).
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @req REQ-CAL-001
 */
static void cal_start(firmware_t *fw, uint32_t now_ms)
{
    if (fw->cal_start_pending && (firmware_state(fw) == DET_STATE_NORMAL)) {
        zerocal_zeros_t old_zero;
        uint8_t ch;

        for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
            old_zero.raw[ch] = fw->config.zero_raw[ch];
        }
        /* Refused while one runs: a second gesture never restarts the 72 h. */
        if (zerocal_start(&fw->cal, &old_zero, now_ms) == GG_OK) {
            firmware_cal_entry_t entry = { .code = EVENTLOG_CAL, .high = EVENTLOG_CAL_START, .low = 0u };

            cal_log_push(fw, now_ms, &entry);
        }
    }
    fw->cal_start_pending = false;
}

/**
 * @brief One sample of the calibration: start, accept, cancel, or the step of the service.
 *
 * Nothing here changes the detection: the readings go on with the stored
 * offsets until a long press stores new ones (REQ-CAL-002).
 *
 * A corrupted calibration state is an internal fault: the run is dropped and the
 * detector latches FAULT at the next sample (relay de-energised), instead of a
 * watchdog reset that would restart the warm-up with the alarms inhibited. If a
 * cancel cause is present in the same sample, the run is only cancelled.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param gas     Selection of this sample.
 * @req REQ-CAL-001 REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005 REQ-SAF-007
 */
static void sample_calibration(firmware_t *fw, uint32_t now_ms, const firmware_gas_t *gas)
{
    zerocal_view_t view;
    uint16_t detail = 0u;

    cal_start(fw, now_ms);
    (void)zerocal_view(&fw->cal, now_ms, &view);   /* Fails only on a NULL pointer. */
    /* The cancel first: a press asked in NORMAL never stores after an alarm in this sample. */
    if ((view.phase != ZEROCAL_IDLE) && cal_cancel_cause(fw, &detail)) {
        firmware_cal_entry_t entry = { .code = EVENTLOG_CAL, .high = EVENTLOG_CAL_CANCELLED, .low = detail };

        (void)zerocal_cancel(&fw->cal);   /* Fails only on a NULL pointer. */
        cal_log_push(fw, now_ms, &entry);
    } else {
        zerocal_sample_t sample;
        zerocal_result_t result;
        uint8_t ch;

        if (fw->cal_accept_pending) {
            cal_accept(fw, now_ms);
        }
        for (ch = 0u; ch < FIRMWARE_CHANNELS; ch++) {
            sample.filtered_raw[ch] = fw->filtered_raw[ch];
            sample.usable[ch] = gas->zero_usable[ch];
        }
        sample.now_ms = now_ms;
        if (zerocal_step(&fw->cal, &sample, &result) == GG_OK) {
            cal_report(fw, now_ms, &result);
        } else {
            (void)zerocal_init(&fw->cal);   /* Fails only on a NULL pointer. */
            fw->pending_fault = DET_FAULT_INTERNAL;
        }
    }
    fw->cal_accept_pending = false;
}

/**
 * @brief Decide whether the warm-up ends at this sample, and extend it once when needed (REQ-ALM-007).
 *
 * At the end of the warm-up, gas between AL1 and AL2 extends it by 60 s. The
 * extension ends as soon as the gas leaves that band: below AL1 the sensor has
 * settled, at AL2 or above a strong leak must not wait. An early end moves
 * warmup_end_ms to now, so the start counter (REQ-SAF-011) and the stuck check
 * (REQ-SAF-003) count from the real end.
 *
 * @param fw      Firmware state, in WARMUP.
 * @param now_ms  Current time.
 * @param more    The gas of this sample is between AL1 and AL2.
 * @return true when the warm-up ends now.
 * @req REQ-ALM-006 REQ-ALM-007
 */
static bool warmup_due(firmware_t *fw, uint32_t now_ms, bool more)
{
    /* Differences from the start, so the comparison stays right when the timer wraps. */
    bool time_up = (now_ms - fw->start_ms) >= (fw->warmup_end_ms - fw->start_ms);
    bool end = false;

    if (fw->warmup_extended) {
        end = time_up || !more;
        if (!time_up && !more) {
            fw->warmup_end_ms = now_ms;
        }
    } else if (time_up && more) {
        fw->warmup_extended = true;
        fw->warmup_end_ms = now_ms + FIRMWARE_WARMUP_EXTRA_MS;
    } else {
        end = time_up;
    }
    return end;
}

/**
 * @brief End the warm-up when it is due, or extend it once while the gas is between AL1 and AL2.
 *
 * A sample with no valid channel is never a reason to extend: the warm-up ends
 * on time and the detector enters FAULT.
 *
 * @param fw      Firmware state, in WARMUP.
 * @param now_ms  Current time.
 * @param gas     Selection of this sample.
 * @return The first error, or GG_OK.
 * @req REQ-ALM-006 REQ-ALM-007
 */
static gg_status_t warmup_update(firmware_t *fw, uint32_t now_ms, const firmware_gas_t *gas)
{
    bool more = false;
    bool end = false;
    gg_status_t status = GG_OK;

    if (gas->any_valid) {
        status = detector_warmup_more(&fw->det, gas->max_conc, &more);
    }
    if (status == GG_OK) {
        end = warmup_due(fw, now_ms, more);
    }
    if (end) {
        fw->warmup_extended = false;
        status = detector_end_warmup(&fw->det);
    }
    return status;
}

/**
 * @brief Run the detector on one sample, log a change of mode and end the silence it may carry.
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param gas     Selection of this sample; no valid channel is a fault.
 * @return The first error, or GG_OK.
 */
static gg_status_t sample_detector_step(firmware_t *fw, uint32_t now_ms, const firmware_gas_t *gas)
{
    gg_status_t status = GG_OK;
    detector_state_t before = firmware_state(fw);
    detector_state_t after;
    detector_input_t input;

    if (before == DET_STATE_WARMUP) {
        status = warmup_update(fw, now_ms, gas);
    }
    if (status == GG_OK) {
        /* Filled only now: a failed step above leaves the pending requests and faults for the next sample. */
        sample_fill_input(fw, now_ms, gas, &input);
        status = detector_step(&fw->det, &input);
    }
    if (status == GG_OK) {
        after = firmware_state(fw);
        if (after != before) {
            eventlog_entry_t event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_MODE_CHANGE, (uint16_t)after };

            /* A silence belongs to the alarm it was given for: any change of state ends it,
             * so a later alarm sounds again (REQ-HMI-004). */
            status = hmi_silence_init(&fw->silence);
            if (status == GG_OK) {
                status = eventlog_append(&event);
            }
        }
    }
    return status;
}

/**
 * @brief Log a fault that started since the last sample.
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @return The first error, or GG_OK.
 */
static gg_status_t sample_report_fault(firmware_t *fw, uint32_t now_ms)
{
    gg_status_t status;
    bool new_fault = false;
    detector_fault_code_t fault_code = DET_FAULT_NONE;

    status = detector_take_new_fault(&fw->det, &new_fault, &fault_code);
    /* The reset-loop fault was logged at boot, before anything else could fail (REQ-SAF-011). */
    if ((status == GG_OK) && new_fault && (fault_code != DET_FAULT_RESET_LOOP)) {
        eventlog_entry_t event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_FAULT, (uint16_t)fault_code };

        status = eventlog_append(&event);
    }
    return status;
}

/**
 * @brief A long press in NORMAL: store the calibration during its decision, or run the functional test.
 * @param fw      Firmware state.
 * @param now_ms  Time of the long press.
 * @req REQ-CAL-005 REQ-HMI-006
 */
static void act_long_in_normal(firmware_t *fw, uint32_t now_ms)
{
    zerocal_view_t view;

    (void)zerocal_view(&fw->cal, now_ms, &view);   /* Fails only on a NULL pointer. */
    if (view.phase == ZEROCAL_DECISION) {
        /* This press answers the calibration: no functional test (REQ-CAL-005). */
        fw->cal_accept_pending = true;
        fw->cal_accept_ms = now_ms;
    } else {
        fw->test_running = true;
        fw->test_start_ms = now_ms;
    }
}

/**
 * @brief Act on a push-button event: acknowledge, reset request or functional test.
 *
 * A short press silences an alarm (REQ-HMI-004). A long press in ALARM_2 asks for
 * the latch reset (REQ-HMI-005). In NORMAL it stores the offsets during the
 * decision of a calibration (REQ-CAL-005), and starts the functional test
 * otherwise (REQ-HMI-006); while the gesture lock is set it does neither
 * (REQ-CAL-001). Other states ignore a long press.
 *
 * @param fw      Firmware state.
 * @param event   Event of the push button.
 * @param now_ms  Current time.
 * @param locked  Gesture lock (hmi_combo_step()): the long press must not act in NORMAL.
 * @return GG_OK or the error of the silence.
 * @req REQ-HMI-004 REQ-HMI-005 REQ-HMI-006 REQ-CAL-001 REQ-CAL-005
 */
static gg_status_t act_button(hmi_press_event_t event, firmware_t *fw, uint32_t now_ms, bool locked)
{
    detector_state_t state = firmware_state(fw);
    gg_status_t status = GG_OK;

    if (event == HMI_PRESS_SHORT) {
        status = hmi_acknowledge(state, &fw->silence, now_ms);
    } else if (event == HMI_PRESS_LONG) {
        if (state == DET_STATE_ALARM_2) {
            fw->reset_pending = true;
        } else if ((state == DET_STATE_NORMAL) && !locked) {
            act_long_in_normal(fw, now_ms);
        } else {
            /* No long-press action in the other states. */
        }
    } else {
        /* No event: nothing to do. */
    }
    return status;
}

/**
 * @brief A touch of 3 s in NORMAL asks for MAINTENANCE (REQ-HMI-008).
 *
 * The detector still refuses it when the gas is at or above AL1 - hysteresis; the request
 * is then dropped at the next sample.
 * While the gesture lock is set, the touch is part of the gesture and asks for nothing (REQ-CAL-001).
 * @param fw      Firmware state.
 * @param event   Event of the touch sensor.
 * @param now_ms  Current time.
 * @param locked  Gesture lock (hmi_combo_step()): the touch must not act.
 * @req REQ-HMI-008 REQ-CAL-001
 */
static void act_touch(hmi_press_event_t event, firmware_t *fw, uint32_t now_ms, bool locked)
{
    if ((event == HMI_PRESS_LONG) && !locked && (firmware_state(fw) == DET_STATE_NORMAL)) {
        fw->maint_pending = true;
        fw->maint_start_ms = now_ms;
    }
}

/**
 * @brief End the functional test when its time is over (REQ-HMI-006).
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 */
static void expire_test(firmware_t *fw, uint32_t now_ms)
{
    if (fw->test_running && ((now_ms - fw->test_start_ms) >= HMI_TEST_TOTAL_MS)) {
        fw->test_running = false;
    }
}

/** @brief Output levels for one instant. */
typedef struct {
    bool relay;    /**< Relay coil level: true = energised. */
    bool buzzer;   /**< Buzzer level: true = sounding. */
} firmware_levels_t;

/**
 * @brief Relay and buzzer levels for this instant (REQ-SAF-001, REQ-HMI-003, REQ-HMI-006).
 *
 * The detector decides first. The buzzer adds the test beep while the test runs.
 * The test can only release the relay, never energise it.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @param levels  Receives the levels.
 * @return GG_OK, or the detector error.
 */
static gg_status_t output_levels(const firmware_t *fw, uint32_t now_ms, firmware_levels_t *levels)
{
    gg_status_t status = detector_relay_energised(&fw->det, &levels->relay);
    hmi_test_out_t test;
    bool running = false;

    if (status == GG_OK) {
        status = hmi_buzzer_on(firmware_state(fw), &fw->silence, now_ms, &levels->buzzer);
    }
    if ((status == GG_OK) && fw->test_running) {
        status = hmi_test_outputs(now_ms - fw->test_start_ms, &test, &running);
        levels->relay = levels->relay && test.relay_energised;
        levels->buzzer = levels->buzzer || test.buzzer;
    }
    return status;
}

/**
 * @brief Boot: count the start, log the reset cause, load the configuration, start the detector.
 * @req REQ-SAF-006 REQ-CFG-002 REQ-SAF-011
 */
gg_status_t firmware_boot(firmware_t *fw, hal_reset_cause_t cause, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else {
        uint8_t starts = 0u;

        /* Defaults until the load: the `cfg` answer is never read from unset memory. */
        (void)config_defaults(&fw->config);   /* Fails only on a NULL pointer. */
        fw->config_source = CONFIG_SRC_DEFAULTS;
        status = boot_count_start(&starts);
        fw->start_ms = now_ms;
        fw->start_count_cleared = false;
        fw->bandgap_from_ms = now_ms;
        fw->bandgap_wait_ms = FIRMWARE_BANDGAP_FIRST_MS;
        if (status == GG_OK) {
            status = boot_load_config(&fw->config, &fw->config_source, cause, now_ms);
        }
        if (status == GG_OK) {
            status = boot_start_detector(fw, &fw->config, now_ms);
        }
        if (status == GG_OK) {
            status = boot_init_channels(fw);
        }
        if (status == GG_OK) {
            status = boot_init_inputs(fw);
        }
        if (status == GG_OK) {
            status = relay_init();
        }
        if (status == GG_OK) {
            status = buzzer_init();
        }
        if ((status == GG_OK) && (starts > FIRMWARE_SHORT_STARTS_MAX)) {
            /* Reset loop (REQ-SAF-011): FAULT at the first sample, the relay stays off.
             * The fault is logged here at each such start, so the log shows it even if
             * the start fails later. */
            eventlog_entry_t loop_event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_FAULT,
                                            (uint16_t)DET_FAULT_RESET_LOOP };

            fw->pending_fault = DET_FAULT_RESET_LOOP;
            status = eventlog_append(&loop_event);
        }
    }
    return status;
}

/**
 * @brief One sampling step.
 * @req REQ-ALM-001 REQ-SAF-007 REQ-LOG-001 REQ-FUN-004 REQ-FUN-007 REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005
 */
gg_status_t firmware_sample(firmware_t *fw, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else {
        firmware_gas_t gas;
        bool peak_written = false;

        /* The temperature is read first, so this sample's gas reading uses it. */
        sample_temperature(fw);
        status = sample_gas(fw, now_ms, &gas);
        if (status == GG_OK) {
            status = sample_report_channels(fw, now_ms);
        }
        if (status == GG_OK) {
            status = sample_zero_watch(fw, now_ms, &gas);
        }
        if (status == GG_OK) {
            detector_state_t before = firmware_state(fw);

            /* A peak queued by an earlier sample: written before this one can queue more. */
            peak_written = maint_peak_log_next(fw, now_ms);
            fw->last_conc = gas.max_conc;
            status = sample_detector_step(fw, now_ms, &gas);
            maint_peak_track(fw, &gas, before);
        }
        if (status == GG_OK) {
            status = sample_report_fault(fw, now_ms);
        }
        if ((status == GG_OK) && !peak_written) {
            /* An entry queued by an earlier sample: at most one record (PEAK or
             * calibration) per sample (F47). A long press can store the offsets
             * just below in the same sample; with an entry still queued, that
             * sample may pass 100 ms and log one false OVERRUN, never three in
             * a row (F58). */
            cal_log_next(fw);
        }
        if (status == GG_OK) {
            /* After the detector, so this sample's state can cancel the calibration. */
            sample_calibration(fw, now_ms, &gas);
        }
    }
    return status;
}

/**
 * @brief Debounce both inputs and run their press tracking.
 * @param fw          Firmware state.
 * @param now_ms      Current time.
 * @param button_raw  Raw button level, true when high: the button module drives high when pressed.
 * @param touch_raw   Raw touch level, true when touched.
 * @return The first error, or GG_OK.
 */
static gg_status_t inputs_update(firmware_t *fw, uint32_t now_ms, bool button_raw, bool touch_raw)
{
    bool button_pressed = false;
    bool touch_pressed = false;
    hmi_press_event_t button_event = HMI_PRESS_NONE;
    hmi_press_event_t touch_event = HMI_PRESS_NONE;
    bool gesture = false;
    bool locked = false;
    gg_status_t status = button_step(&fw->button_db, button_raw, now_ms, &button_pressed);

    if (status == GG_OK) {
        status = button_step(&fw->touch_db, touch_raw, now_ms, &touch_pressed);
    }
    if (status == GG_OK) {
        status = hmi_press_step(&fw->button_press, button_pressed, now_ms, &button_event);
    }
    if (status == GG_OK) {
        status = hmi_press_step(&fw->touch_press, touch_pressed, now_ms, &touch_event);
    }
    if (status == GG_OK) {
        status = hmi_combo_step(&fw->combo, button_pressed, touch_pressed, now_ms, &gesture, &locked);
    }
    if (status == GG_OK) {
        status = act_button(button_event, fw, now_ms, locked);
    }
    if (status == GG_OK) {
        act_touch(touch_event, fw, now_ms, locked);
        if (gesture && (firmware_state(fw) == DET_STATE_NORMAL)) {
            fw->cal_start_pending = true;   /* Started at the next sample (REQ-CAL-001). */
        }
        expire_test(fw, now_ms);
    }
    return status;
}

/**
 * @brief Operator inputs.
 * @req REQ-HMI-004 REQ-HMI-005 REQ-HMI-006 REQ-HMI-007 REQ-HMI-008 REQ-CAL-001 REQ-CAL-005
 */
gg_status_t firmware_inputs(firmware_t *fw, uint32_t now_ms, bool button_raw, bool touch_raw)
{
    gg_status_t status = GG_OK;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else {
        status = inputs_update(fw, now_ms, button_raw, touch_raw);
    }
    return status;
}

/**
 * @brief Drive the outputs from the detector state.
 * @req REQ-SAF-001 REQ-HMI-003 REQ-HMI-006
 */
gg_status_t firmware_output(const firmware_t *fw, uint32_t now_ms)
{
    gg_status_t status = GG_OK;
    firmware_levels_t levels;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else {
        status = output_levels(fw, now_ms, &levels);
        if (status == GG_OK) {
            status = relay_set(levels.relay);
        }
        if (status == GG_OK) {
            status = buzzer_set(levels.buzzer);
        }
    }
    return status;
}

/**
 * @brief Stack check: a fault when the free stack is low, or when it cannot be measured.
 * @param fw  Firmware state.
 * @req REQ-SAF-009
 */
static void health_stack(firmware_t *fw)
{
    uint16_t free_bytes = 0u;

    /* A stack that cannot be measured is treated as a low stack (fail-safe). */
    if ((hal_stack_free_bytes(&free_bytes) != GG_OK) || (free_bytes < FIRMWARE_STACK_MIN_FREE)) {
        fw->pending_fault = DET_FAULT_STACK;
    }
}

/**
 * @brief Measure the bandgap once.
 * @param raw  Receives the raw reading; left unchanged if the read fails.
 * @return true when the read fails or the value is out of tolerance: the readings cannot be trusted.
 * @req REQ-SAF-004
 */
static bool bandgap_bad(uint16_t *raw)
{
    bool ok = false;
    gg_status_t status = hal_adc_read_bandgap(raw);

    if (status == GG_OK) {
        status = diag_bandgap_ok(*raw, &ok);
    }
    return (status != GG_OK) || !ok;
}

/**
 * @brief Measure the bandgap when it is due; a fault when two measurements in a row are bad (REQ-SAF-004).
 *
 * The first measurement waits 2 s after the start: the supply dips for a moment
 * when it is plugged (bench, 2026-11-27). A bad measurement is measured again 1 s
 * later, and only a second bad one is the fault, so a short dip is no fault. The
 * first bad value since boot is logged with its raw reading (0 if the read
 * failed), confirmed or not, so a dip seen on the board can be diagnosed. Later
 * ones are not: the log is written on events, not once a minute (REQ-LOG-003).
 * The wait is counted from the last measurement, so the timer wrap does not matter.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @req REQ-SAF-004 REQ-LOG-003
 */
static void health_bandgap(firmware_t *fw, uint32_t now_ms)
{
    uint16_t raw = 0u;

    if ((now_ms - fw->bandgap_from_ms) >= fw->bandgap_wait_ms) {
        bool bad = bandgap_bad(&raw);

        /* From the actual time: a late health call delays the next measurement by
         * at most one call, and never makes two measurements in a row. */
        fw->bandgap_from_ms = now_ms;
        fw->bandgap_wait_ms = FIRMWARE_BANDGAP_PERIOD_MS;
        if (bad && fw->bandgap_suspect) {
            fw->pending_fault = DET_FAULT_INPUT;   /* Two bad measurements in a row: the fault. */
            fw->bandgap_suspect = false;
        } else if (bad) {
            fw->bandgap_suspect = true;
            fw->bandgap_wait_ms = FIRMWARE_BANDGAP_CONFIRM_MS;
        } else {
            fw->bandgap_suspect = false;
        }
        if (bad && !fw->bandgap_logged) {
            eventlog_entry_t event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_BANDGAP, raw };

            fw->bandgap_logged = true;
            /* Diagnostic entry only: a failed write must not stop the cycle, or the
             * watchdog reset would clear any pending fault (stack, or a later
             * confirmation) before it latches (F44). */
            (void)eventlog_append(&event);
        }
    }
}

/**
 * @brief 60 s after the end of the warm-up, clear the start counter: the next start is a normal one (REQ-SAF-011).
 *
 * The warm-up does not count, so a start that hangs during or right after it is
 * still counted as short. A failed write is tried again at the next health check;
 * it never stops the cycle.
 *
 * @param fw      Firmware state.
 * @param now_ms  Current time.
 * @req REQ-SAF-011
 */
static void health_start_count(firmware_t *fw, uint32_t now_ms)
{
    /* Differences from the start, so the comparison stays right when the timer wraps. */
    uint32_t warmup_ms = fw->warmup_end_ms - fw->start_ms;

    if (!fw->start_count_cleared && ((now_ms - fw->start_ms) >= (warmup_ms + FIRMWARE_STABLE_RUN_MS))) {
        uint8_t bytes[FIRMWARE_START_COUNT_BYTES];

        bytes[0] = 0u;
        bytes[1] = (uint8_t)~bytes[0];
        if (hal_eeprom_write(FIRMWARE_ADDR_START_COUNT, bytes, FIRMWARE_START_COUNT_BYTES) == GG_OK) {
            fw->start_count_cleared = true;
        }
    }
}

gg_status_t firmware_health(firmware_t *fw, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else {
        health_stack(fw);
        health_bandgap(fw, now_ms);
        health_start_count(fw, now_ms);
    }
    return status;
}

/**
 * @brief Scheduler cycle report.
 * @req REQ-SAF-008
 */
gg_status_t firmware_report_timing(firmware_t *fw, bool overrun, bool fault, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else {
        if (overrun) {
            eventlog_entry_t event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_OVERRUN, 0u };

            status = eventlog_append(&event);
        }
        if ((status == GG_OK) && fault) {
            fw->pending_fault = DET_FAULT_TIMING;
        }
    }
    return status;
}

/**
 * @brief Snapshot of the `status` command.
 * @req REQ-LOG-005
 */
gg_status_t firmware_status(const firmware_t *fw, cli_status_t *out)
{
    gg_status_t status = GG_OK;

    if ((fw == NULL) || (out == NULL)) {
        status = GG_ERR_NULL;
    } else {
        out->state = (uint8_t)firmware_state(fw);
        out->conc = fw->last_conc;
        out->raw_mq5 = fw->last_raw[FIRMWARE_CHANNEL_MQ5];
        out->raw_mq2 = fw->last_raw[FIRMWARE_CHANNEL_MQ2];
        out->raw_temp = fw->temp_raw;
        out->temp_valid = fw->temp_valid;
    }
    return status;
}

/**
 * @brief Fill the answer of the `cfg` command from the configuration loaded at boot.
 * @req REQ-LOG-006
 */
gg_status_t firmware_config(const firmware_t *fw, cli_config_t *out)
{
    gg_status_t status = GG_OK;

    if ((fw == NULL) || (out == NULL)) {
        status = GG_ERR_NULL;
    } else {
        out->al1 = fw->config.al1;
        out->al2 = fw->config.al2;
        out->hysteresis = fw->config.hysteresis;
        out->warmup_s = fw->config.warmup_s;
        out->zero_mq5 = fw->config.zero_raw[CONFIG_CH_MQ5];
        out->zero_mq2 = fw->config.zero_raw[CONFIG_CH_MQ2];
        out->source = (uint8_t)fw->config_source;
    }
    return status;
}

/**
 * @brief Current detector state.
 * @req REQ-ALM-001
 */
detector_state_t firmware_state(const firmware_t *fw)
{
    detector_state_t state = DET_STATE_FAULT;

    if (fw != NULL) {
        if (detector_state(&fw->det, &state) != GG_OK) {
            state = DET_STATE_FAULT;
        }
    }
    return state;
}

/**
 * @brief Log a display that did not answer at boot.
 * @req REQ-HMI-001
 */
gg_status_t firmware_report_display(const firmware_t *fw, bool present, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if (fw == NULL) {
        status = GG_ERR_NULL;
    } else if (!present) {
        eventlog_entry_t event = { now_ms / FIRMWARE_MS_PER_S, EVENTLOG_DISPLAY_FAULT, 0u };

        status = eventlog_append(&event);
    } else {
        /* Present: nothing to log. */
    }
    return status;
}

/**
 * @brief Concentration of the last sample.
 * @req REQ-HMI-001
 */
gg_conc_t firmware_concentration(const firmware_t *fw)
{
    gg_conc_t conc = 0;

    if (fw != NULL) {
        conc = fw->last_conc;
    }
    return conc;
}

/**
 * @brief Whether the warm-up is in its 60 s extension.
 * @req REQ-ALM-007
 */
bool firmware_warmup_extended(const firmware_t *fw)
{
    bool extended = false;

    if (fw != NULL) {
        extended = fw->warmup_extended && (firmware_state(fw) == DET_STATE_WARMUP);
    }
    return extended;
}

/**
 * @brief Whether a zero offset is out of date.
 * @req REQ-HMI-011 REQ-FUN-007
 */
bool firmware_recal(const firmware_t *fw)
{
    bool recal = false;

    if (fw != NULL) {
        recal = fw->recal;
    }
    return recal;
}

/**
 * @brief What the display shows of the calibration.
 * @req REQ-CAL-002 REQ-CAL-005
 */
gg_status_t firmware_cal_view(const firmware_t *fw, uint32_t now_ms, zerocal_view_t *view)
{
    gg_status_t status = GG_OK;

    if ((fw == NULL) || (view == NULL)) {
        status = GG_ERR_NULL;
    } else {
        status = zerocal_view(&fw->cal, now_ms, view);
    }
    return status;
}

/**
 * @brief Whether the functional test is running.
 * @req REQ-HMI-006
 */
bool firmware_test_running(const firmware_t *fw)
{
    bool running = false;

    if (fw != NULL) {
        running = fw->test_running;
    }
    return running;
}

/**
 * @brief Whether the relay coil should be energised now.
 * @req REQ-SAF-001
 */
gg_status_t firmware_relay_energised(const firmware_t *fw, bool *energised)
{
    gg_status_t status = GG_OK;

    if ((fw == NULL) || (energised == NULL)) {
        status = GG_ERR_NULL;
    } else {
        status = detector_relay_energised(&fw->det, energised);
    }
    return status;
}
