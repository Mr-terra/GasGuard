/**
 * @file hmi.c
 * @brief Operator interface logic: press classification, silence, buzzer patterns, functional test.
 *
 * How it works
 * ------------
 * A press is classified when it ends (short, under 1 s) or when it reaches 3 s
 * while still held (long, reported once). A short press on an alarm silences
 * the buzzer; the silence is tied to the alarm level it was given for, so a
 * higher alarm sounds again, and an ALARM_2 gets 60 s of silence in all,
 * counted from its first press (later presses do not extend it). Each
 * buzzer pattern is a phase of the time modulo its period: the buzzer sounds
 * in the first part of each period. The functional test is a fixed sequence of
 * six one-second steps, after which the caller returns to NORMAL. The first row
 * of the LCD is a fixed text per state, replaced by `TEST` or `WARMUP +1 MIN`.
 * Next to `NORMAL` it shows a running calibration (`CAL` and the hours left), the
 * old and new offsets of its decision, or `RECAL` when a zero offset is out of
 * date; the text is built into the 16 characters and never past them.
 * The calibration gesture is both inputs pressed less than 1 s apart, then held
 * together for 5 s. From the start of such a pair until both are released, the
 * gesture keeps a lock that the firmware reads to stop the long press of each
 * input from acting. An input stuck held makes no pair, so no lock (FMEA F26).
 *
 * @req REQ-HMI-001 REQ-HMI-003 REQ-HMI-004 REQ-HMI-005 REQ-HMI-006 REQ-HMI-007 REQ-HMI-011
 * @req REQ-CAL-001 REQ-CAL-002 REQ-CAL-005
 */
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "app/hmi/hmi.h"
#include "common/gg_types/gg_types.h"

/** @brief Digits of the integer part of a concentration (up to 5 for an int16). */
#define HMI_LEL_DIGITS 5u

/** @brief Base of the decimal numbers written on the LCD. */
#define HMI_DECIMAL_BASE 10u

/** @brief ASCII codes used by the formatter. */
#define HMI_ASCII_ZERO 48u
#define HMI_ASCII_POINT 46u

/** @brief Backlight levels used by the functional test. */
#define HMI_LEVEL_OFF 0x00u
#define HMI_LEVEL_FULL 0xFFu

/** @brief Step of the functional test in which the relay is de-energised, then energised again. */
#define HMI_TEST_STEP_RELAY_OFF 4u

/** @brief Buzzer pattern of one state: on for on_ms at the start of each period_ms. */
typedef struct {
    uint32_t period_ms;  /**< Period of the pattern, in milliseconds. */
    uint32_t on_ms;      /**< Time at the start of each period during which the buzzer sounds. */
} hmi_pattern_t;

/**
 * @brief Fill in the pattern of a state (REQ-HMI-003).
 *
 * Quiet states get a pattern that is never on (period 1, on 0). An unknown
 * state gets one that is always on, so the operator notices it.
 *
 * @param state    Detector state.
 * @param pattern  Receives the pattern. Must not be NULL.
 */
static void pattern_of(detector_state_t state, hmi_pattern_t *pattern)
{
    switch (state) {
        case DET_STATE_ALARM_1:
            pattern->period_ms = HMI_ALARM_1_PERIOD_MS;
            pattern->on_ms = HMI_ALARM_1_ON_MS;
            break;
        case DET_STATE_ALARM_2:
            pattern->period_ms = HMI_ALARM_2_PERIOD_MS;
            pattern->on_ms = HMI_ALARM_2_ON_MS;
            break;
        case DET_STATE_FAULT:
            pattern->period_ms = HMI_FAULT_PERIOD_MS;
            pattern->on_ms = HMI_FAULT_BEEP_MS;
            break;
        case DET_STATE_WARMUP:
        case DET_STATE_NORMAL:
        case DET_STATE_MAINTENANCE:
            pattern->period_ms = 1u;
            pattern->on_ms = 0u;
            break;
        default:
            pattern->period_ms = 1u;
            pattern->on_ms = 1u;
            break;
    }
}

/** @brief True when the state can be silenced (REQ-HMI-004). */
static bool is_alarm(detector_state_t state)
{
    return (state == DET_STATE_ALARM_1) || (state == DET_STATE_ALARM_2);
}

/** @brief True while the silence granted by an acknowledge still applies. */
static bool silence_applies(detector_state_t state, const hmi_silence_t *silence, uint32_t now_ms)
{
    bool applies = silence->active && (silence->state == state);

    if (applies && (state == DET_STATE_ALARM_2)) {
        /* REQ-HMI-004: an ALARM_2 silence never lasts more than 60 s. Unsigned difference handles wrap. */
        applies = (now_ms - silence->since_ms) < HMI_ALARM_2_SILENCE_MAX_MS;
    }
    return applies;
}

gg_status_t hmi_press_init(hmi_press_t *press)
{
    gg_status_t status = GG_OK;

    if (press == NULL) {
        status = GG_ERR_NULL;
    } else {
        press->held = false;
        press->long_sent = false;
        press->since_ms = 0u;
    }
    return status;
}

/** @brief Start of a press: remember when it began. */
static void press_begin(hmi_press_t *press, uint32_t now_ms)
{
    press->held = true;
    press->long_sent = false;
    press->since_ms = now_ms;
}

/** @brief End of a press: a short one is reported, a long one already was or is dropped. */
static hmi_press_event_t press_end(hmi_press_t *press, uint32_t now_ms)
{
    hmi_press_event_t event = HMI_PRESS_NONE;

    press->held = false;
    if (!press->long_sent && ((now_ms - press->since_ms) < HMI_SHORT_PRESS_MAX_MS)) {
        event = HMI_PRESS_SHORT;
    }
    return event;
}

gg_status_t hmi_press_step(hmi_press_t *press, bool pressed, uint32_t now_ms, hmi_press_event_t *event)
{
    gg_status_t status = GG_OK;

    if ((press == NULL) || (event == NULL)) {
        status = GG_ERR_NULL;
    } else {
        *event = HMI_PRESS_NONE;
        if (pressed && !press->held) {
            press_begin(press, now_ms);
        } else if (pressed && !press->long_sent && ((now_ms - press->since_ms) >= HMI_LONG_PRESS_MS)) {
            press->long_sent = true;
            *event = HMI_PRESS_LONG;
        } else if (!pressed && press->held) {
            *event = press_end(press, now_ms);
        } else {
            /* Still held with the long press already reported, or still released: nothing. */
        }
    }
    return status;
}

/**
 * @brief Reset the gesture tracking.
 * @req REQ-CAL-001
 */
gg_status_t hmi_combo_init(hmi_combo_t *combo)
{
    gg_status_t status = GG_OK;

    if (combo == NULL) {
        status = GG_ERR_NULL;
    } else {
        combo->button = false;
        combo->touch = false;
        combo->paired = false;
        combo->locked = false;
        combo->sent = false;
        combo->button_ms = 0u;
        combo->touch_ms = 0u;
        combo->since_ms = 0u;
    }
    return status;
}

/**
 * @brief Note the start of each press and whether both inputs make a pair (REQ-CAL-001).
 * @param combo   Tracker.
 * @param button  Button level.
 * @param touch   Touch level.
 * @param now_ms  Current time.
 * @req REQ-CAL-001
 */
static void combo_pair(hmi_combo_t *combo, bool button, bool touch, uint32_t now_ms)
{
    bool both = button && touch;

    if (button && !combo->button) {
        combo->button_ms = now_ms;
    }
    if (touch && !combo->touch) {
        combo->touch_ms = now_ms;
    }
    if (both && !(combo->button && combo->touch)) {
        /* Both held from this step: one of them was pressed now, so one of the two
         * times below is 0 and their sum is the gap between the presses. */
        uint32_t gap = (now_ms - combo->button_ms) + (now_ms - combo->touch_ms);

        combo->paired = gap < HMI_CAL_PAIR_MS;
        combo->since_ms = now_ms;
        combo->sent = false;
    } else if (!both) {
        combo->paired = false;
    } else {
        /* Still both held: the pair stays as it is. */
    }
    combo->button = button;
    combo->touch = touch;
}

/**
 * @brief Update the pair and the lock from the two levels; true on the step that completes the gesture.
 * @param combo   Tracker.
 * @param button  Button level.
 * @param touch   Touch level.
 * @param now_ms  Current time.
 * @return true once per pair, when both have been held HMI_CAL_GESTURE_MS.
 * @req REQ-CAL-001
 */
static bool combo_track(hmi_combo_t *combo, bool button, bool touch, uint32_t now_ms)
{
    bool gesture = false;

    combo_pair(combo, button, touch, now_ms);
    if (combo->paired) {
        combo->locked = true;
        if (!combo->sent && ((now_ms - combo->since_ms) >= HMI_CAL_GESTURE_MS)) {
            combo->sent = true;
            gesture = true;
        }
    } else if (!button && !touch) {
        combo->locked = false;   /* Only when both are released. */
    } else {
        /* One held, or both without a pair: the lock stays as it is. */
    }
    return gesture;
}

/**
 * @brief Feed the levels of both inputs.
 * @req REQ-CAL-001
 */
gg_status_t hmi_combo_step(hmi_combo_t *combo, bool button, bool touch, uint32_t now_ms, bool *out_gesture,
                           bool *out_locked)
{
    gg_status_t status = GG_OK;

    if ((combo == NULL) || (out_gesture == NULL) || (out_locked == NULL)) {
        status = GG_ERR_NULL;
    } else {
        *out_gesture = combo_track(combo, button, touch, now_ms);
        *out_locked = combo->locked;
    }
    return status;
}

gg_status_t hmi_silence_init(hmi_silence_t *silence)
{
    gg_status_t status = GG_OK;

    if (silence == NULL) {
        status = GG_ERR_NULL;
    } else {
        silence->active = false;
        silence->state = DET_STATE_NORMAL;
        silence->since_ms = 0u;
    }
    return status;
}

gg_status_t hmi_acknowledge(detector_state_t state, hmi_silence_t *silence, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if (silence == NULL) {
        status = GG_ERR_NULL;
    } else {
        /* REQ-HMI-004: 60 s of silence per ALARM_2, counted from the first press.
         * A new press in the same ALARM_2 keeps that start, so pressing again
         * cannot keep ALARM_2 quiet. The firmware clears the silence at any change
         * of state: a new ALARM_2 gets its own 60 s. */
        bool alarm_2_already_silenced = (state == DET_STATE_ALARM_2) && silence->active
                                        && (silence->state == DET_STATE_ALARM_2);

        /* Only an alarm can be silenced; a fault keeps its beep (REQ-HMI-003). */
        if (is_alarm(state) && !alarm_2_already_silenced) {
            silence->active = true;
            silence->state = state;
            silence->since_ms = now_ms;
        }
    }
    return status;
}

gg_status_t hmi_buzzer_on(detector_state_t state, const hmi_silence_t *silence, uint32_t now_ms, bool *on)
{
    gg_status_t status = GG_OK;
    hmi_pattern_t pattern;

    if ((silence == NULL) || (on == NULL)) {
        status = GG_ERR_NULL;
    } else if (is_alarm(state) && silence_applies(state, silence, now_ms)) {
        *on = false;
    } else {
        pattern_of(state, &pattern);
        *on = (now_ms % pattern.period_ms) < pattern.on_ms;
    }
    return status;
}

/** @brief Backlight levels of the functional test step: red, then green, then blue, then yellow. */
static void test_colour(uint32_t step, hmi_test_out_t *out)
{
    out->red = HMI_LEVEL_OFF;
    out->green = HMI_LEVEL_OFF;
    out->blue = HMI_LEVEL_OFF;
    switch (step) {
        case 0u:
            out->red = HMI_LEVEL_FULL;
            break;
        case 1u:
            out->green = HMI_LEVEL_FULL;
            break;
        case 2u:
            out->blue = HMI_LEVEL_FULL;
            break;
        case 3u:
            out->red = HMI_LEVEL_FULL;
            out->green = HMI_LEVEL_FULL;
            break;
        default:
            break;   /* Steps 4 and 5: colours off, the relay is tested. */
    }
}

gg_status_t hmi_test_outputs(uint32_t elapsed_ms, hmi_test_out_t *out, bool *running)
{
    gg_status_t status = GG_OK;
    uint32_t step = elapsed_ms / HMI_TEST_STEP_MS;

    if ((out == NULL) || (running == NULL)) {
        status = GG_ERR_NULL;
    } else {
        *running = (elapsed_ms < HMI_TEST_TOTAL_MS);
        test_colour(step, out);
        out->buzzer = (step == 0u);
        out->relay_energised = (step != HMI_TEST_STEP_RELAY_OFF);
    }
    return status;
}

/**
 * @brief Write the integer part, then the tenth, then the unit (REQ-HMI-001).
 * @param value  Concentration, zero or more, in 0.1 %LEL.
 * @param out    Buffer of at least HMI_LEL_TEXT_MAX bytes.
 */
static void format_lel_digits(uint16_t value, char *out)
{
    /* Unit written after the number, with its zero terminator. */
    static const char lel_unit[] = " %LEL";
    uint16_t whole = value / HMI_DECIMAL_BASE;
    uint8_t tenth = 0u;
    uint8_t digits[HMI_LEL_DIGITS];
    uint8_t n = 0u;
    uint8_t pos = 0u;
    uint8_t i;

    /* Integer digits come out least significant first; write them back to front. */
    do {
        digits[n] = (uint8_t)(HMI_ASCII_ZERO + (uint8_t)(whole % HMI_DECIMAL_BASE));
        n++;
        whole = whole / HMI_DECIMAL_BASE;
    } while ((whole > 0u) && (n < HMI_LEL_DIGITS));
    while (n > 0u) {
        n--;
        out[pos] = (char)digits[n];
        pos++;
    }
    out[pos] = (char)HMI_ASCII_POINT;
    pos++;
    tenth = (uint8_t)(HMI_ASCII_ZERO + (uint8_t)(value % HMI_DECIMAL_BASE));
    out[pos] = (char)tenth;
    pos++;
    for (i = 0u; i < (uint8_t)sizeof(lel_unit); i++) {
        out[pos] = lel_unit[i];
        pos++;
    }
}

gg_status_t hmi_format_lel(gg_conc_t conc, char *out, uint8_t size)
{
    gg_status_t status = GG_OK;

    if (out == NULL) {
        status = GG_ERR_NULL;
    } else if (size < HMI_LEL_TEXT_MAX) {
        status = GG_ERR_RANGE;
    } else {
        uint16_t value = (conc < 0) ? 0u : (uint16_t)conc;

        format_lel_digits(value, out);
    }
    return status;
}

/**
 * @brief Text of a detector state on the first row.
 * @param state  Detector state.
 * @return A zero-terminated text; `FAULT` for an unknown state.
 * @req REQ-HMI-001
 */
static const char *state_text(detector_state_t state)
{
    const char *text = "FAULT";

    switch (state) {
        case DET_STATE_WARMUP:
            text = "WARMUP";
            break;
        case DET_STATE_NORMAL:
            text = "NORMAL";
            break;
        case DET_STATE_ALARM_1:
            text = "ALARM 1";
            break;
        case DET_STATE_ALARM_2:
            text = "ALARM 2";
            break;
        case DET_STATE_FAULT:
            text = "FAULT";
            break;
        case DET_STATE_MAINTENANCE:
            text = "MAINT";
            break;
        default:
            /* Not a state: the display says FAULT, the detector itself raises it. */
            text = "FAULT";
            break;
    }
    return text;
}

/** @brief First-row text being built: at most 16 characters, then the terminator. */
typedef struct {
    char *text;   /**< Buffer of HMI_ROW_TEXT_MAX bytes. */
    uint8_t len;  /**< Characters written so far. */
} hmi_row_out_t;

/** @brief Digits of a raw offset or a number of hours (up to 5 for a uint16). */
#define HMI_ROW_DIGITS 5u

/**
 * @brief Append one character; a character past the 16 is dropped.
 * @param row  Text being built.
 * @param c    Character.
 * @req REQ-HMI-001
 */
static void row_char(hmi_row_out_t *row, char c)
{
    if (row->len < (HMI_ROW_TEXT_MAX - 1u)) {
        row->text[row->len] = c;
        row->len++;
    }
}

/**
 * @brief Append a zero-terminated text, cut at the 16 characters.
 * @param row   Text being built.
 * @param text  Text to append.
 * @req REQ-HMI-001
 */
static void row_add(hmi_row_out_t *row, const char *text)
{
    uint8_t i = 0u;

    while ((text[i] != '\0') && (row->len < (HMI_ROW_TEXT_MAX - 1u))) {
        row->text[row->len] = text[i];
        row->len++;
        i++;
    }
}

/**
 * @brief Append a number in decimal, cut at the 16 characters.
 * @param row    Text being built.
 * @param value  Number.
 * @req REQ-CAL-005
 */
static void row_number(hmi_row_out_t *row, uint16_t value)
{
    uint8_t digits[HMI_ROW_DIGITS];
    uint8_t n = 0u;
    uint16_t rest = value;

    /* Least significant digit first; written back to front. */
    do {
        digits[n] = (uint8_t)(HMI_ASCII_ZERO + (uint8_t)(rest % HMI_DECIMAL_BASE));
        n++;
        rest = rest / HMI_DECIMAL_BASE;
    } while ((rest > 0u) && (n < HMI_ROW_DIGITS));
    while (n > 0u) {
        n--;
        row_char(row, (char)digits[n]);
    }
}

/**
 * @brief Append the calibration text: `NORMAL CAL <h>H` while it runs,
 *        `Z <old>><new> <old>><new>` (MQ-5, then MQ-2) during the decision.
 * @param row  Text being built.
 * @param cal  Calibration view, RUNNING or DECISION.
 * @req REQ-CAL-002 REQ-CAL-005
 */
static void row_calibration(hmi_row_out_t *row, const zerocal_view_t *cal)
{
    if (cal->phase == ZEROCAL_RUNNING) {
        row_add(row, "NORMAL CAL ");
        row_number(row, cal->hours_left);
        row_add(row, "H");
    } else {
        row_add(row, "Z ");
        row_number(row, cal->old_zero.raw[CONFIG_CH_MQ5]);
        row_add(row, ">");
        row_number(row, cal->new_zero.raw[CONFIG_CH_MQ5]);
        row_add(row, " ");
        row_number(row, cal->old_zero.raw[CONFIG_CH_MQ2]);
        row_add(row, ">");
        row_number(row, cal->new_zero.raw[CONFIG_CH_MQ2]);
    }
}

/**
 * @brief Text of the first row in NORMAL: the calibration, `RECAL`, or the state alone.
 * @param row  Inputs, state NORMAL.
 * @param out  Text being built.
 * @req REQ-HMI-011 REQ-CAL-002 REQ-CAL-005
 */
static void row_normal(const hmi_row_t *row, hmi_row_out_t *out)
{
    if ((row->cal.phase == ZEROCAL_RUNNING) || (row->cal.phase == ZEROCAL_DECISION)) {
        row_calibration(out, &row->cal);
    } else if (row->recal) {
        row_add(out, "NORMAL RECAL");
    } else {
        row_add(out, "NORMAL");
    }
}

/**
 * @brief Text of the first row: the test, the warm-up extension, the calibration, or the state.
 * @req REQ-HMI-001 REQ-HMI-011 REQ-ALM-007 REQ-HMI-006 REQ-CAL-002 REQ-CAL-005
 */
gg_status_t hmi_row_text(const hmi_row_t *row, char *out, uint8_t size)
{
    gg_status_t status = GG_OK;

    if ((row == NULL) || (out == NULL)) {
        status = GG_ERR_NULL;
    } else if (size < HMI_ROW_TEXT_MAX) {
        status = GG_ERR_RANGE;
    } else {
        hmi_row_out_t text;

        text.text = out;
        text.len = 0u;
        if (row->test) {
            row_add(&text, "TEST");
        } else if (row->extended) {
            row_add(&text, "WARMUP +1 MIN");
        } else if (row->state == DET_STATE_NORMAL) {
            row_normal(row, &text);
        } else {
            row_add(&text, state_text(row->state));
        }
        out[text.len] = '\0';
    }
    return status;
}
