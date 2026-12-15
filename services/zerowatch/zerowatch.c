/**
 * @file zerowatch.c
 * @brief Zero offset watch: a filtered value more than 5 LSB under its zero for 1 h.
 *
 * How it works
 * ------------
 * Each sample asks one question: is the filtered value more than 5 LSB under
 * the zero offset (value + 5 < zero, computed on 32 bits so nothing wraps)? The
 * first "yes" starts a run and remembers its time; each "yes" keeps the lowest
 * value. A "no", or a sample that is not usable (warm-up, read error, range
 * fault), ends the run. When a run has lasted one hour, the event is given with
 * the lowest value, once: the watch then stays quiet until the next init (one
 * report per channel per boot). The time is compared as a difference of
 * unsigned values, so the 49-day wrap of the millisecond timer does not matter.
 *
 * @req REQ-FUN-007
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/gg_types/gg_types.h"
#include "services/zerowatch/zerowatch.h"

/**
 * @brief Start a watch: no run, nothing reported.
 * @req REQ-FUN-007
 */
gg_status_t zerowatch_init(zerowatch_t *watch)
{
    gg_status_t status = GG_OK;

    if (watch == NULL) {
        status = GG_ERR_NULL;
    } else {
        watch->running = false;
        watch->reported = false;
        watch->start_ms = 0u;
        watch->lowest = 0u;
    }
    return status;
}

/**
 * @brief True when the sample is usable and more than the margin under its zero.
 * @param sample  The sample.
 * @return true when it counts towards the hour.
 * @req REQ-FUN-007
 */
static bool is_under_zero(const zerowatch_sample_t *sample)
{
    uint32_t with_margin = (uint32_t)sample->filtered_raw + ZEROWATCH_MARGIN_LSB;

    return sample->usable && (with_margin < (uint32_t)sample->zero_raw);
}

/**
 * @brief Take one sample; report the event when the value has been under the zero for one hour.
 * @req REQ-FUN-007
 */
gg_status_t zerowatch_step(zerowatch_t *watch, const zerowatch_sample_t *sample, bool *out_event,
                           uint16_t *out_lowest)
{
    gg_status_t status = GG_OK;

    if ((watch == NULL) || (sample == NULL) || (out_event == NULL) || (out_lowest == NULL)) {
        status = GG_ERR_NULL;
    } else {
        *out_event = false;
        if (watch->reported) {
            /* Once per boot: nothing more until the next init. */
        } else if (!is_under_zero(sample)) {
            watch->running = false;
        } else if (!watch->running) {
            watch->running = true;
            watch->start_ms = sample->now_ms;
            watch->lowest = sample->filtered_raw;
        } else {
            if (sample->filtered_raw < watch->lowest) {
                watch->lowest = sample->filtered_raw;
            }
            if ((sample->now_ms - watch->start_ms) >= ZEROWATCH_HOLD_MS) {
                watch->reported = true;
                *out_event = true;
                *out_lowest = watch->lowest;
            }
        }
    }
    return status;
}
