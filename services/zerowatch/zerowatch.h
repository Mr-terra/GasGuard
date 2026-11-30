/**
 * @file zerowatch.h
 * @brief Zero offset watch: a filtered value more than 5 LSB under its zero for 1 h.
 *
 * One watch per gas channel. It tells that the zero offset of the channel is
 * above its clean air, so a leak reads low by the gap (FMEA F45, F53), and the
 * offsets should be calibrated again. It only reports: nothing in the detection
 * changes. It reports once per boot.
 *
 * @req REQ-FUN-007
 */
#ifndef ZEROWATCH_H
// DEV-02: include guard, not an unused macro
// cppcheck-suppress misra-c2012-2.5
#define ZEROWATCH_H

#include <stdbool.h>
#include <stdint.h>

#include "common/gg_types/gg_types.h"

/** @brief A value counts when it is more than this many LSB under the zero (REQ-FUN-007). */
#define ZEROWATCH_MARGIN_LSB 5u
/** @brief Time under the zero before the event, in milliseconds: one hour (REQ-FUN-007). */
#define ZEROWATCH_HOLD_MS 3600000u

/** @brief One sample of a channel, as the firmware sees it. */
typedef struct {
    uint16_t filtered_raw;  /**< Filtered raw ADC value (median then average). */
    uint16_t zero_raw;      /**< Zero offset of the channel, raw ADC. */
    bool usable;            /**< The reading is real clean-air data: outside warm-up, read and in range, no range fault. */
    uint32_t now_ms;        /**< Time of the sample. */
} zerowatch_sample_t;

/** @brief State of one watch. */
typedef struct {
    bool running;      /**< The value is under the zero since start_ms. */
    bool reported;     /**< The event was given since the last init. */
    uint32_t start_ms; /**< Time of the first sample of this run under the zero. */
    uint16_t lowest;   /**< Lowest filtered value of this run. */
} zerowatch_t;

/**
 * @brief Start a watch: no run, nothing reported.
 * @param watch  Watch to start. Must not be NULL.
 * @return GG_OK, or GG_ERR_NULL.
 * @req REQ-FUN-007
 */
gg_status_t zerowatch_init(zerowatch_t *watch);

/**
 * @brief Take one sample; report the event when the value has been under the zero for one hour.
 *
 * "Under the zero" is filtered_raw + 5 < zero_raw. A sample that is not under
 * it, or not usable, ends the run, and the next one starts the hour again. The
 * event is given once; later samples report nothing until zerowatch_init().
 *
 * @param watch       Watch. Must not be NULL.
 * @param sample      The sample. Must not be NULL.
 * @param out_event   Receives true on the sample that gives the event. Must not be NULL.
 * @param out_lowest  Receives the lowest filtered value of the hour when out_event is
 *                    true; left unchanged otherwise. Must not be NULL.
 * @return GG_OK, or GG_ERR_NULL.
 * @req REQ-FUN-007
 */
gg_status_t zerowatch_step(zerowatch_t *watch, const zerowatch_sample_t *sample, bool *out_event,
                           uint16_t *out_lowest);

#endif /* ZEROWATCH_H */
