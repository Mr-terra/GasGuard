/**
 * @file zerocal.c
 * @brief On-board zero calibration: 72 h of clean air, the lowest filtered value of each channel.
 *
 * How it works
 * ------------
 * A start remembers the stored offsets and the time, and sets every candidate
 * to ZEROCAL_NO_VALUE. During the run, each usable sample lowers the candidate
 * of its channel to the lowest filtered value seen: a leak only raises the
 * readings, so the lowest value is the cleanest air of the 72 h. The step that
 * reaches 72 h checks each candidate: at most the ceiling of its channel, and
 * at most 30 raw from the stored offset (the distance is taken on 32 bits, so
 * nothing wraps). One candidate outside refuses the whole run; otherwise the
 * decision starts, and the operator has 10 min to accept. Times are compared as
 * unsigned differences, so the 49-day wrap of the millisecond timer does not
 * matter; a difference of half the timer range or more means a sample stamped
 * before the start, which is ignored. The accept checks the 10 min itself. The
 * module never stores anything: the firmware does it on accept.
 *
 * @req REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/gg_types/gg_types.h"
#include "services/config/config.h"
#include "services/zerocal/zerocal.h"

/** @brief Highest offset accepted per channel (REQ-CAL-004). */
static const uint16_t k_zerocal_ceiling[ZEROCAL_CHANNELS] = {
    [CONFIG_CH_MQ5] = CONFIG_ZERO_MQ5_MAX,
    [CONFIG_CH_MQ2] = CONFIG_ZERO_MQ2_MAX
};

/**
 * @brief True when a time is stamped before the start of the run or of the decision.
 * @param cal     Calibration.
 * @param now_ms  Time to check.
 * @return true when the unsigned difference is ZEROCAL_PAST_MS or more.
 * @req REQ-CAL-002 REQ-CAL-005
 */
static bool before_start(const zerocal_t *cal, uint32_t now_ms)
{
    return (now_ms - cal->since_ms) >= ZEROCAL_PAST_MS;
}

/**
 * @brief Time since the start of the run or of the decision; 0 for a time stamped before it.
 * @param cal     Calibration.
 * @param now_ms  Current time.
 * @return The elapsed time, in milliseconds.
 * @req REQ-CAL-002 REQ-CAL-005
 */
static uint32_t elapsed_ms(const zerocal_t *cal, uint32_t now_ms)
{
    uint32_t elapsed = 0u;

    if (!before_start(cal, now_ms)) {
        elapsed = now_ms - cal->since_ms;
    }
    return elapsed;
}

/**
 * @brief Set a calibration to IDLE.
 * @req REQ-CAL-003
 */
gg_status_t zerocal_init(zerocal_t *cal)
{
    gg_status_t status = GG_OK;

    if (cal == NULL) {
        status = GG_ERR_NULL;
    } else {
        uint8_t ch;

        cal->phase = ZEROCAL_IDLE;
        cal->since_ms = 0u;
        for (ch = 0u; ch < ZEROCAL_CHANNELS; ch++) {
            cal->old_zero.raw[ch] = 0u;
            cal->lowest.raw[ch] = ZEROCAL_NO_VALUE;
        }
    }
    return status;
}

/**
 * @brief Start a 72 h run from IDLE.
 * @req REQ-CAL-001 REQ-CAL-002
 */
gg_status_t zerocal_start(zerocal_t *cal, const zerocal_zeros_t *old_zero, uint32_t now_ms)
{
    gg_status_t status = GG_OK;

    if ((cal == NULL) || (old_zero == NULL)) {
        status = GG_ERR_NULL;
    } else if ((cal->phase != ZEROCAL_IDLE) || (old_zero->raw[CONFIG_CH_MQ5] > k_zerocal_ceiling[CONFIG_CH_MQ5])
               || (old_zero->raw[CONFIG_CH_MQ2] > k_zerocal_ceiling[CONFIG_CH_MQ2])) {
        /* A second gesture never restarts the 72 h; offsets above a ceiling are a
         * caller error, since the configuration validates them. */
        status = GG_ERR_RANGE;
    } else {
        uint8_t ch;

        cal->phase = ZEROCAL_RUNNING;
        cal->since_ms = now_ms;
        cal->old_zero = *old_zero;
        for (ch = 0u; ch < ZEROCAL_CHANNELS; ch++) {
            cal->lowest.raw[ch] = ZEROCAL_NO_VALUE;
        }
    }
    return status;
}

/**
 * @brief Cancel a calibration.
 * @req REQ-CAL-003
 */
gg_status_t zerocal_cancel(zerocal_t *cal)
{
    gg_status_t status = GG_OK;

    if (cal == NULL) {
        status = GG_ERR_NULL;
    } else {
        cal->phase = ZEROCAL_IDLE;
    }
    return status;
}

/**
 * @brief True when a candidate passes both checks of its channel (REQ-CAL-004).
 * @param ch         Channel index.
 * @param candidate  Lowest value of the run.
 * @param stored     Offset stored at the start.
 * @return true when the candidate may be offered to the operator.
 * @req REQ-CAL-004
 */
static bool candidate_ok(uint8_t ch, uint16_t candidate, uint16_t stored)
{
    /* On 32 bits, the larger minus the smaller: never negative, never wrapped. */
    uint32_t distance = (candidate > stored) ? ((uint32_t)candidate - stored) : ((uint32_t)stored - candidate);

    return (candidate <= k_zerocal_ceiling[ch]) && (distance <= ZEROCAL_CHANGE_MAX);
}

/**
 * @brief End of the run: check the candidates, then start the decision or refuse.
 * @param cal     Calibration, RUNNING.
 * @param now_ms  Time of the end.
 * @param result  Receives READY or REFUSED, with the candidates.
 * @req REQ-CAL-002 REQ-CAL-004
 */
static void run_end(zerocal_t *cal, uint32_t now_ms, zerocal_result_t *result)
{
    uint8_t ch;

    result->event = ZEROCAL_EVENT_READY;
    result->measured = cal->lowest;
    for (ch = 0u; (ch < ZEROCAL_CHANNELS) && (result->event == ZEROCAL_EVENT_READY); ch++) {
        if (!candidate_ok(ch, cal->lowest.raw[ch], cal->old_zero.raw[ch])) {
            result->event = ZEROCAL_EVENT_REFUSED;
            result->channel = ch;
        }
    }
    if (result->event == ZEROCAL_EVENT_READY) {
        cal->phase = ZEROCAL_DECISION;
        cal->since_ms = now_ms;
    } else {
        cal->phase = ZEROCAL_IDLE;
    }
}

/**
 * @brief One sample of the run: keep the lowest usable values, end the run after 72 h.
 * @param cal     Calibration, RUNNING.
 * @param sample  The sample.
 * @param result  Receives READY or REFUSED at the end.
 * @req REQ-CAL-002
 */
static void run_step(zerocal_t *cal, const zerocal_sample_t *sample, zerocal_result_t *result)
{
    if (!before_start(cal, sample->now_ms)) {
        uint8_t ch;

        /* Not stamped before the start: it counts. */
        for (ch = 0u; ch < ZEROCAL_CHANNELS; ch++) {
            if (sample->usable[ch] && (sample->filtered_raw[ch] < cal->lowest.raw[ch])) {
                cal->lowest.raw[ch] = sample->filtered_raw[ch];
            }
        }
        if (elapsed_ms(cal, sample->now_ms) >= ZEROCAL_RUN_MS) {
            run_end(cal, sample->now_ms, result);
        }
    }
}

/**
 * @brief Take one sample.
 * @req REQ-CAL-002 REQ-CAL-004 REQ-CAL-005
 */
gg_status_t zerocal_step(zerocal_t *cal, const zerocal_sample_t *sample, zerocal_result_t *result)
{
    gg_status_t status = GG_OK;

    if ((cal == NULL) || (sample == NULL) || (result == NULL)) {
        status = GG_ERR_NULL;
    } else {
        result->event = ZEROCAL_EVENT_NONE;
        result->channel = 0u;
        result->measured = cal->lowest;
        if (cal->phase == ZEROCAL_RUNNING) {
            run_step(cal, sample, result);
        } else if (cal->phase == ZEROCAL_DECISION) {
            if (elapsed_ms(cal, sample->now_ms) >= ZEROCAL_DECISION_MS) {
                cal->phase = ZEROCAL_IDLE;
                result->event = ZEROCAL_EVENT_TIMEOUT;
            }
        } else if (cal->phase == ZEROCAL_IDLE) {
            /* Nothing to do. */
        } else {
            status = GG_ERR_RANGE;   /* Not a phase: corrupted state, never ignored. */
        }
    }
    return status;
}

/**
 * @brief Accept the result during the decision.
 * @req REQ-CAL-005
 */
gg_status_t zerocal_accept(zerocal_t *cal, uint32_t now_ms, zerocal_zeros_t *new_zero)
{
    gg_status_t status = GG_OK;

    if ((cal == NULL) || (new_zero == NULL)) {
        status = GG_ERR_NULL;
    } else if (cal->phase != ZEROCAL_DECISION) {
        status = GG_ERR_RANGE;
    } else if (elapsed_ms(cal, now_ms) >= ZEROCAL_DECISION_MS) {
        status = GG_ERR_TIMEOUT;   /* Too late: the next step logs the timeout. */
    } else {
        *new_zero = cal->lowest;
        cal->phase = ZEROCAL_IDLE;
    }
    return status;
}

/**
 * @brief Hours left in a run, rounded up: 72 at the start, 1 in the last hour, 0 once over.
 * @param cal     Calibration, RUNNING.
 * @param now_ms  Current time.
 * @return The hours left.
 * @req REQ-CAL-002
 */
static uint8_t hours_left(const zerocal_t *cal, uint32_t now_ms)
{
    uint32_t elapsed = elapsed_ms(cal, now_ms);   /* A time before the start reads as 72 h left. */
    uint32_t hours = 0u;

    if (elapsed < ZEROCAL_RUN_MS) {
        uint32_t left_ms = ZEROCAL_RUN_MS - elapsed;

        hours = (left_ms + (ZEROCAL_HOUR_MS - 1u)) / ZEROCAL_HOUR_MS;
    }
    return (uint8_t)hours;   /* At most ZEROCAL_RUN_HOURS (72): fits. */
}

/**
 * @brief What the display shows.
 * @req REQ-CAL-002 REQ-CAL-005
 */
gg_status_t zerocal_view(const zerocal_t *cal, uint32_t now_ms, zerocal_view_t *view)
{
    gg_status_t status = GG_OK;

    if ((cal == NULL) || (view == NULL)) {
        status = GG_ERR_NULL;
    } else {
        view->phase = cal->phase;
        view->hours_left = 0u;
        view->old_zero = cal->old_zero;
        view->new_zero = cal->lowest;
        if (cal->phase == ZEROCAL_RUNNING) {
            view->hours_left = hours_left(cal, now_ms);
        }
    }
    return status;
}
