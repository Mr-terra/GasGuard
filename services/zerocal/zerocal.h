/**
 * @file zerocal.h
 * @brief On-board zero calibration: 72 h of clean air, the lowest filtered value of each channel.
 *
 * The firmware starts a calibration from NORMAL with the stored zero offsets.
 * For 72 h each usable sample lowers the candidate offset of its channel to the
 * lowest filtered value seen. At the end the candidates are checked against the
 * ceiling of their channel and against the stored offset (at most 30 raw away):
 * a candidate outside is refused, otherwise the operator has 10 min to accept
 * them. The module only decides: the firmware cancels it, stores the offsets
 * and writes the log. Nothing in the detection changes during a calibration.
 *
 * @req REQ-CAL-002 REQ-CAL-003 REQ-CAL-004 REQ-CAL-005
 */
#ifndef ZEROCAL_H
// DEV-02: include guard, not an unused macro
// cppcheck-suppress misra-c2012-2.5
#define ZEROCAL_H

#include <stdbool.h>
#include <stdint.h>

#include "common/gg_types/gg_types.h"
#include "services/config/config.h"

/** @brief Gas channels calibrated, in the order of config_t.zero_raw. */
#define ZEROCAL_CHANNELS CONFIG_CHANNELS
/** @brief One hour, in milliseconds: the unit of the time left on the LCD (REQ-CAL-002). */
#define ZEROCAL_HOUR_MS 3600000u
/** @brief Length of a calibration run, in hours (REQ-CAL-002). */
#define ZEROCAL_RUN_HOURS 72u
/** @brief Length of a calibration run, in milliseconds: 72 h (REQ-CAL-002). */
#define ZEROCAL_RUN_MS (ZEROCAL_RUN_HOURS * ZEROCAL_HOUR_MS)
/**
 * @brief A time this far or more after the start is taken as before it.
 *
 * Half the range of the 32-bit timer (24.8 days), far above the 72 h of a run:
 * a sample stamped a little before the start gives a huge unsigned difference,
 * and must not end the run on its first step.
 */
#define ZEROCAL_PAST_MS 0x80000000u
/** @brief Time given to the operator to accept the result, in milliseconds: 10 min (REQ-CAL-005). */
#define ZEROCAL_DECISION_MS 600000u
/** @brief Largest change of an offset in one calibration, in raw counts (REQ-CAL-004). */
#define ZEROCAL_CHANGE_MAX 30u
/** @brief Candidate of a channel that had no usable sample: above every ceiling, so it is refused. */
#define ZEROCAL_NO_VALUE 0xFFFFu
#if (ZEROCAL_NO_VALUE <= CONFIG_ZERO_MQ5_MAX) || (ZEROCAL_NO_VALUE <= CONFIG_ZERO_MQ2_MAX)
#error "ZEROCAL_NO_VALUE must be above every ceiling, so a channel without data is refused"
#endif

/** @brief One zero offset per channel, raw ADC counts. */
typedef struct {
    uint16_t raw[ZEROCAL_CHANNELS]; /**< Offset of each channel (CONFIG_CH_MQ5, CONFIG_CH_MQ2). */
} zerocal_zeros_t;

/** @brief Phase of a calibration. */
typedef enum {
    ZEROCAL_IDLE = 0,  /**< No calibration. */
    ZEROCAL_RUNNING,   /**< The 72 h run: the lowest values are kept. */
    ZEROCAL_DECISION   /**< The run is over and passed the checks: waiting for the operator, 10 min. */
} zerocal_phase_t;

/** @brief What one step decided. */
typedef enum {
    ZEROCAL_EVENT_NONE = 0, /**< Nothing new. */
    ZEROCAL_EVENT_READY,    /**< The run ended and passed the checks: the decision starts. */
    ZEROCAL_EVENT_REFUSED,  /**< The run ended and a candidate failed a check: nothing to store. */
    ZEROCAL_EVENT_TIMEOUT   /**< The decision time ran out without an accept: nothing to store. */
} zerocal_event_t;

/** @brief Result of one step. */
typedef struct {
    zerocal_event_t event;    /**< What happened. */
    uint8_t channel;          /**< With ZEROCAL_EVENT_REFUSED: the first channel that failed a check. */
    zerocal_zeros_t measured; /**< With READY or REFUSED: the candidate offsets, the lowest value of each channel. */
} zerocal_result_t;

/** @brief One sample of both channels, as the firmware sees it. */
typedef struct {
    uint16_t filtered_raw[ZEROCAL_CHANNELS]; /**< Filtered raw ADC value of each channel. */
    bool usable[ZEROCAL_CHANNELS];           /**< The reading of the channel is real data (read, in range; stuck counts, ADR-9). */
    uint32_t now_ms;                         /**< Time of the sample. */
} zerocal_sample_t;

/** @brief State of the calibration. One instance, owned by the firmware. */
typedef struct {
    zerocal_phase_t phase;    /**< Current phase. */
    uint32_t since_ms;        /**< Start of the run, then start of the decision. */
    zerocal_zeros_t old_zero; /**< Offsets stored when the calibration started. */
    zerocal_zeros_t lowest;   /**< Lowest usable filtered value of each channel so far. */
} zerocal_t;

/** @brief What the display needs. */
typedef struct {
    zerocal_phase_t phase;    /**< Current phase. */
    uint8_t hours_left;       /**< RUNNING: hours left, rounded up (72 at the start, 1 in the last hour); 0 otherwise. */
    zerocal_zeros_t old_zero; /**< Offsets stored when the calibration started. */
    zerocal_zeros_t new_zero; /**< DECISION: the candidates; RUNNING: the lowest values so far. */
} zerocal_view_t;

/**
 * @brief Set a calibration to IDLE.
 * @param cal  Calibration. Must not be NULL.
 * @return GG_OK, or GG_ERR_NULL.
 * @req REQ-CAL-003
 */
// DEV-05: service API, called by app/firmware and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t zerocal_init(zerocal_t *cal);

/**
 * @brief Start a 72 h run from IDLE.
 * @param cal       Calibration. Must not be NULL.
 * @param old_zero  Offsets stored now. Must not be NULL.
 * @param now_ms    Start time.
 * @return GG_OK, GG_ERR_NULL, or GG_ERR_RANGE if a calibration is already running or
 *         waiting for its decision (it goes on unchanged), or if a stored offset is
 *         above the ceiling of its channel (nothing starts).
 * @req REQ-CAL-001 REQ-CAL-002
 */
// DEV-05: service API, called by app/firmware and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t zerocal_start(zerocal_t *cal, const zerocal_zeros_t *old_zero, uint32_t now_ms);

/**
 * @brief Cancel a calibration: back to IDLE, nothing to store.
 * @param cal  Calibration. Must not be NULL.
 * @return GG_OK, or GG_ERR_NULL.
 * @req REQ-CAL-003
 */
// DEV-05: service API, called by app/firmware and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t zerocal_cancel(zerocal_t *cal);

/**
 * @brief Take one sample: keep the lowest values, end the run after 72 h, end the decision after 10 min.
 *
 * At the end of the run each candidate must be at most its channel ceiling
 * (CONFIG_ZERO_MQ5_MAX, CONFIG_ZERO_MQ2_MAX) and at most ZEROCAL_CHANGE_MAX away
 * from the stored offset; otherwise the run is refused and the phase goes back
 * to IDLE. A channel with no usable sample in the run is refused. A sample
 * stamped before the start (ZEROCAL_PAST_MS) is ignored.
 *
 * @param cal     Calibration. Must not be NULL.
 * @param sample  The sample. Must not be NULL.
 * @param result  Receives what happened. Must not be NULL.
 * @return GG_OK, GG_ERR_NULL, or GG_ERR_RANGE if the phase is not a known one
 *         (corrupted state: the caller treats it as an internal fault).
 * @req REQ-CAL-002 REQ-CAL-004 REQ-CAL-005
 */
// DEV-05: service API, called by app/firmware and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t zerocal_step(zerocal_t *cal, const zerocal_sample_t *sample, zerocal_result_t *result);

/**
 * @brief Accept the result during the decision: back to IDLE, with the offsets to store.
 *
 * The 10 min are checked here too, so an accept that comes after them is
 * refused even when no step has ended the decision yet.
 *
 * @param cal       Calibration. Must not be NULL.
 * @param now_ms    Time of the accept.
 * @param new_zero  Receives the offsets to store. Must not be NULL.
 * @return GG_OK, GG_ERR_NULL, GG_ERR_RANGE outside the decision, or GG_ERR_TIMEOUT
 *         after its 10 min (nothing changes in both cases).
 * @req REQ-CAL-005
 */
// DEV-05: service API, called by app/firmware and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t zerocal_accept(zerocal_t *cal, uint32_t now_ms, zerocal_zeros_t *new_zero);

/**
 * @brief What the display shows: the phase, the hours left, the old and new offsets.
 * @param cal     Calibration. Must not be NULL.
 * @param now_ms  Current time.
 * @param view    Receives the view. Must not be NULL.
 * @return GG_OK, or GG_ERR_NULL.
 * @req REQ-CAL-002 REQ-CAL-005
 */
// DEV-05: service API, called by app/firmware and tests; cppcheck sees one caller at this stage
// cppcheck-suppress misra-c2012-8.7
gg_status_t zerocal_view(const zerocal_t *cal, uint32_t now_ms, zerocal_view_t *view);

#endif /* ZEROCAL_H */
