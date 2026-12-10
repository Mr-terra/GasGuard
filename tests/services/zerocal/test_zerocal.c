/* Unit tests for services/zerocal: 72 h run, lowest values, guards, decision (REQ-CAL-002 .. REQ-CAL-005). */
#include "unity.h"
#include "common/gg_types/gg_types.h"
#include "services/config/config.h"
#include "services/zerocal/zerocal.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* DEV-03: Unity hooks, called by the framework; MISRA 8.6 and unusedFunction do not apply. */
// cppcheck-suppress misra-c2012-8.6
void setUp(void);
// cppcheck-suppress misra-c2012-8.6
void tearDown(void);

/** @brief Stored offsets at the start of most tests: the bench values of the MQ-5 and the MQ-2. */
#define ZC_OLD_MQ5 111u
#define ZC_OLD_MQ2 35u
/** @brief Clean-air values a few counts under the stored offsets: a normal result. */
#define ZC_NEW_MQ5 108u
#define ZC_NEW_MQ2 33u
/** @brief Step between two samples in the long runs; the module is timed, not counted. */
#define ZC_STEP_MS 60000u
/** @brief Time of the last sample before the end of a run started at 0. */
#define ZC_LAST_BEFORE_END_MS (ZEROCAL_RUN_MS - 1u)

/** @brief Value of the word right after the calibration: a write past its arrays changes it. */
#define ZC_CANARY 0x5A5Au

/** @brief The calibration under test, with a canary right after it. */
static struct {
    zerocal_t cal;      /**< Calibration under test. */
    uint16_t canary;    /**< Must still read ZC_CANARY after every test. */
} s_box;

void setUp(void)
{
    s_box.canary = ZC_CANARY;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_HEX16(ZC_CANARY, s_box.canary);
}

/** @brief Start a run at the given time with the given stored offsets. */
static void zc_start(uint16_t old_mq5, uint16_t old_mq2, uint32_t now_ms)
{
    zerocal_zeros_t old_zero;

    old_zero.raw[CONFIG_CH_MQ5] = old_mq5;
    old_zero.raw[CONFIG_CH_MQ2] = old_mq2;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_start(&s_box.cal, &old_zero, now_ms));
}

/** @brief One sample of both channels, both usable or both not; returns what the step decided. */
static zerocal_result_t zc_step(uint16_t mq5, uint16_t mq2, bool usable, uint32_t now_ms)
{
    zerocal_sample_t sample;
    zerocal_result_t result;

    /* Every byte set, padding included: a read past the arrays finds "usable" and a low value. */
    (void)memset(&sample, 0xFF, sizeof(sample));
    sample.filtered_raw[CONFIG_CH_MQ5] = mq5;
    sample.filtered_raw[CONFIG_CH_MQ2] = mq2;
    sample.usable[CONFIG_CH_MQ5] = usable;
    sample.usable[CONFIG_CH_MQ2] = usable;
    sample.now_ms = now_ms;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_step(&s_box.cal, &sample, &result));
    return result;
}

/**
 * @brief Usable samples of the same values every ZC_STEP_MS from from_ms up to, and including, to_ms.
 * @param last  Receives the result of the last step that decided something; left unchanged if none did.
 * @return The number of steps that decided something.
 */
static uint32_t zc_run(uint16_t mq5, uint16_t mq2, uint32_t from_ms, uint32_t to_ms, zerocal_result_t *last)
{
    uint32_t events = 0u;
    uint32_t t = from_ms;
    bool more = true;

    while (more) {
        zerocal_result_t result = zc_step(mq5, mq2, true, t);

        if (result.event != ZEROCAL_EVENT_NONE) {
            events++;
            *last = result;
        }
        more = ((to_ms - t) >= ZC_STEP_MS);
        t += ZC_STEP_MS;
    }
    return events;
}

/** @brief A whole run from 0 at constant values, then the end sample at 72 h: returns the end result. */
static zerocal_result_t zc_full_run(uint16_t old_mq5, uint16_t old_mq2, uint16_t mq5, uint16_t mq2)
{
    zerocal_result_t last;

    last.event = ZEROCAL_EVENT_NONE;
    zc_start(old_mq5, old_mq2, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, zc_run(mq5, mq2, 0u, ZC_LAST_BEFORE_END_MS - ZC_STEP_MS, &last));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE, zc_step(mq5, mq2, true, ZC_LAST_BEFORE_END_MS).event);
    return zc_step(mq5, mq2, true, ZEROCAL_RUN_MS);
}

/** @brief Phase now. */
static zerocal_phase_t zc_phase(void)
{
    zerocal_view_t view;

    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, 0u, &view));
    return view.phase;
}

/* @verifies REQ-CAL-002 REQ-CAL-005 */
static void test_zerocal_clean_run_is_ready_at_72_h_with_the_lowest_values(void)
{
    zerocal_result_t result;
    zerocal_zeros_t stored;

    TEST_ASSERT_EQUAL_UINT32(259200000u, ZEROCAL_RUN_MS);
    result = zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5, ZC_NEW_MQ2);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, result.event);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, result.measured.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ2, result.measured.raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, zc_phase());
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS, &stored));
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, stored.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ2, stored.raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_keeps_the_lowest_value_of_each_channel_on_its_own(void)
{
    zerocal_result_t last;

    last.event = ZEROCAL_EVENT_NONE;
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    (void)zc_step(110u, 34u, true, 0u);
    (void)zc_step(105u, 36u, true, ZEROCAL_HOUR_MS);        /* MQ-5 lowest here, */
    (void)zc_step(112u, 31u, true, 2u * ZEROCAL_HOUR_MS);   /* MQ-2 lowest here. */
    TEST_ASSERT_EQUAL_UINT32(1u, zc_run(113u, 37u, 3u * ZEROCAL_HOUR_MS, ZEROCAL_RUN_MS, &last));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, last.event);
    TEST_ASSERT_EQUAL_UINT16(105u, last.measured.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(31u, last.measured.raw[CONFIG_CH_MQ2]);
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_unusable_samples_are_never_kept(void)
{
    zerocal_result_t last;
    zerocal_sample_t sample;
    zerocal_result_t result;

    last.event = ZEROCAL_EVENT_NONE;
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    (void)zc_step(90u, 10u, false, 0u);   /* Both out: far too low, and ignored. */
    /* One channel out, the other usable: only the usable one is kept. */
    sample.filtered_raw[CONFIG_CH_MQ5] = 95u;
    sample.filtered_raw[CONFIG_CH_MQ2] = 32u;
    sample.usable[CONFIG_CH_MQ5] = false;
    sample.usable[CONFIG_CH_MQ2] = true;
    sample.now_ms = ZC_STEP_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_step(&s_box.cal, &sample, &result));
    TEST_ASSERT_EQUAL_UINT32(1u, zc_run(ZC_NEW_MQ5, ZC_NEW_MQ2, 2u * ZC_STEP_MS, ZEROCAL_RUN_MS, &last));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, last.event);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, last.measured.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(32u, last.measured.raw[CONFIG_CH_MQ2]);
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_without_a_start_nothing_ever_happens(void)
{
    zerocal_result_t last;

    last.event = ZEROCAL_EVENT_NONE;
    TEST_ASSERT_EQUAL_UINT32(0u, zc_run(ZC_NEW_MQ5, ZC_NEW_MQ2, 0u, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS, &last));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
}

/* @verifies REQ-CAL-001 */
static void test_zerocal_start_while_running_or_deciding_is_refused_and_keeps_the_first_start(void)
{
    zerocal_zeros_t other;
    zerocal_result_t last;

    last.event = ZEROCAL_EVENT_NONE;
    other.raw[CONFIG_CH_MQ5] = 150u;
    other.raw[CONFIG_CH_MQ2] = 70u;
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    TEST_ASSERT_EQUAL_UINT32(0u, zc_run(ZC_NEW_MQ5, ZC_NEW_MQ2, 0u, 10u * ZEROCAL_HOUR_MS, &last));
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_start(&s_box.cal, &other, 10u * ZEROCAL_HOUR_MS));
    /* The run still ends 72 h after the first start, and checks against the first offsets. */
    TEST_ASSERT_EQUAL_UINT32(0u, zc_run(ZC_NEW_MQ5, ZC_NEW_MQ2, 10u * ZEROCAL_HOUR_MS, ZC_LAST_BEFORE_END_MS, &last));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS).event);
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_start(&s_box.cal, &other, ZEROCAL_RUN_MS));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, zc_phase());
}

/* @verifies REQ-CAL-005 */
static void test_zerocal_accept_outside_the_decision_is_refused(void)
{
    zerocal_zeros_t stored;

    stored.raw[CONFIG_CH_MQ5] = 7u;
    stored.raw[CONFIG_CH_MQ2] = 7u;
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS, &stored));   /* IDLE. */
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    (void)zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_HOUR_MS);
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS, &stored));   /* RUNNING: */
    TEST_ASSERT_EQUAL_UINT16(7u, stored.raw[CONFIG_CH_MQ5]);                /* nothing given, */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, zc_phase());                     /* and the run goes on. */
}

/* @verifies REQ-CAL-005 */
static void test_zerocal_decision_times_out_at_10_min_not_before(void)
{
    zerocal_zeros_t stored;

    TEST_ASSERT_EQUAL_UINT32(600000u, ZEROCAL_DECISION_MS);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5, ZC_NEW_MQ2).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS - 1u).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, zc_phase());
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_TIMEOUT,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS, &stored));
}

/* @verifies REQ-CAL-005 */
static void test_zerocal_accept_in_the_last_millisecond_of_the_decision_is_taken(void)
{
    zerocal_zeros_t stored;

    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5, ZC_NEW_MQ2).event);
    (void)zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS - 1u);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS - 1u, &stored));
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, stored.raw[CONFIG_CH_MQ5]);
    /* Accepted: no timeout follows. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS).event);
}

/* @verifies REQ-CAL-003 */
static void test_zerocal_cancel_returns_to_idle_and_nothing_follows(void)
{
    zerocal_result_t last;
    zerocal_zeros_t stored;

    last.event = ZEROCAL_EVENT_NONE;
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    (void)zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_HOUR_MS);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_cancel(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
    TEST_ASSERT_EQUAL_UINT32(0u, zc_run(ZC_NEW_MQ5, ZC_NEW_MQ2, ZEROCAL_HOUR_MS, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS, &last));
    /* Cancelled during the decision: no timeout, nothing to accept. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5, ZC_NEW_MQ2).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_cancel(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS).event);
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS, &stored));
}

/* @verifies REQ-CAL-004 */
static void test_zerocal_change_of_30_is_accepted_and_31_refused_both_ways_on_the_mq5(void)
{
    zerocal_result_t result;

    TEST_ASSERT_EQUAL_UINT32(30u, ZEROCAL_CHANGE_MAX);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5 + 30u, ZC_OLD_MQ2).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    result = zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5 + 31u, ZC_OLD_MQ2);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ5, result.channel);
    TEST_ASSERT_EQUAL_UINT16(ZC_OLD_MQ5 + 31u, result.measured.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5 - 30u, ZC_OLD_MQ2).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5 - 31u, ZC_OLD_MQ2).event);
}

/* @verifies REQ-CAL-004 */
static void test_zerocal_change_of_30_is_accepted_and_31_refused_both_ways_on_the_mq2(void)
{
    zerocal_result_t result;

    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5, ZC_OLD_MQ2 + 30u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    result = zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5, ZC_OLD_MQ2 + 31u);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ2, result.channel);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5, ZC_OLD_MQ2 - 30u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5, ZC_OLD_MQ2 - 31u).event);
}

/* @verifies REQ-CAL-004 */
static void test_zerocal_ceilings_160_and_80_are_accepted_161_and_81_refused(void)
{
    zerocal_result_t result;

    TEST_ASSERT_EQUAL_UINT32(160u, CONFIG_ZERO_MQ5_MAX);
    TEST_ASSERT_EQUAL_UINT32(80u, CONFIG_ZERO_MQ2_MAX);
    /* Stored offsets close to the ceilings, so only the ceiling can refuse. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(150u, 70u, 160u, 80u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    result = zc_full_run(150u, 70u, 161u, 80u);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ5, result.channel);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    result = zc_full_run(150u, 70u, 160u, 81u);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ2, result.channel);
}

/** @brief MQ-2 reading at the start of the slow leak: 31 counts above its stored offset. */
#define ZC_LEAK_START_MQ2 66u

/* @verifies REQ-CAL-004 */
static void test_zerocal_slow_leak_on_the_mq2_is_refused_and_the_mq5_with_it(void)
{
    zerocal_result_t last;
    uint32_t hour;

    last.event = ZEROCAL_EVENT_NONE;
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    /* A leak present the whole run: the MQ-2 never comes down to clean air, and
     * creeps up by one count an hour from 31 counts above its stored offset. */
    for (hour = 0u; hour < 72u; hour++) {
        (void)zc_step(ZC_NEW_MQ5, (uint16_t)(ZC_LEAK_START_MQ2 + hour), true, hour * ZEROCAL_HOUR_MS);
    }
    TEST_ASSERT_EQUAL_UINT32(1u, zc_run(ZC_NEW_MQ5, ZC_OLD_MQ2 + 40u, ZEROCAL_RUN_MS, ZEROCAL_RUN_MS, &last));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, last.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ2, last.channel);
    TEST_ASSERT_EQUAL_UINT16(ZC_LEAK_START_MQ2, last.measured.raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, last.measured.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());   /* Nothing to accept: the MQ-5 is not stored alone. */
}

/* @verifies REQ-CAL-004 */
static void test_zerocal_both_channels_refused_report_the_mq5_first(void)
{
    zerocal_result_t result = zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_OLD_MQ5 + 40u, ZC_OLD_MQ2 + 40u);

    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ5, result.channel);
}

/* @verifies REQ-CAL-004 */
static void test_zerocal_channel_without_a_usable_sample_is_refused(void)
{
    zerocal_sample_t sample;
    zerocal_result_t result;

    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    sample.filtered_raw[CONFIG_CH_MQ5] = ZC_NEW_MQ5;
    sample.filtered_raw[CONFIG_CH_MQ2] = ZC_OLD_MQ2;   /* Would pass, but never usable. */
    sample.usable[CONFIG_CH_MQ5] = true;
    sample.usable[CONFIG_CH_MQ2] = false;
    sample.now_ms = 0u;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_step(&s_box.cal, &sample, &result));
    sample.now_ms = ZEROCAL_RUN_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_step(&s_box.cal, &sample, &result));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_CH_MQ2, result.channel);
    TEST_ASSERT_EQUAL_UINT16(ZEROCAL_NO_VALUE, result.measured.raw[CONFIG_CH_MQ2]);
}

/* @verifies REQ-CAL-004 */
static void test_zerocal_offsets_near_0_and_near_1023_never_wrap(void)
{
    /* 0 stored, 0 measured: no change. 30 stored, 0 measured: exactly 30. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(0u, 0u, 0u, 0u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(30u, 30u, 0u, 0u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    /* 1023 measured against 0 stored, and 0 measured against the highest offset: far apart, refused. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, zc_full_run(0u, 0u, 1023u, 0u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, zc_full_run(CONFIG_ZERO_MQ5_MAX, 0u, 0u, 0u).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    /* 1023 measured against the highest stored offset: above the ceiling. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED,
                          zc_full_run(CONFIG_ZERO_MQ5_MAX, CONFIG_ZERO_MQ2_MAX, 1023u, 1023u).event);
}

/* @verifies REQ-CAL-002 REQ-CAL-005 */
static void test_zerocal_view_gives_the_hours_left_rounded_up_and_the_offsets(void)
{
    zerocal_view_t view;

    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, 0u, &view));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, view.phase);
    TEST_ASSERT_EQUAL_UINT8(0u, view.hours_left);
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, 0u, &view));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, view.phase);
    TEST_ASSERT_EQUAL_UINT8(ZEROCAL_RUN_HOURS, view.hours_left);
    TEST_ASSERT_EQUAL_UINT16(ZC_OLD_MQ5, view.old_zero.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(ZC_OLD_MQ2, view.old_zero.raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZEROCAL_HOUR_MS - 1u, &view));
    TEST_ASSERT_EQUAL_UINT8(ZEROCAL_RUN_HOURS, view.hours_left);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZEROCAL_HOUR_MS, &view));
    TEST_ASSERT_EQUAL_UINT8(71u, view.hours_left);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZEROCAL_RUN_MS - ZEROCAL_HOUR_MS, &view));
    TEST_ASSERT_EQUAL_UINT8(1u, view.hours_left);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZC_LAST_BEFORE_END_MS, &view));
    TEST_ASSERT_EQUAL_UINT8(1u, view.hours_left);
    /* A view late, after the end but before the step that ends the run: 0, never a wrap. */
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZEROCAL_RUN_MS + ZEROCAL_HOUR_MS, &view));
    TEST_ASSERT_EQUAL_UINT8(0u, view.hours_left);
    (void)zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_HOUR_MS);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZEROCAL_HOUR_MS, &view));
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, view.new_zero.raw[CONFIG_CH_MQ5]);   /* Lowest so far. */
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ2, view.new_zero.raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_step(ZC_NEW_MQ5 + 1u, ZC_NEW_MQ2 + 1u, true, ZEROCAL_RUN_MS).event);
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, ZEROCAL_RUN_MS, &view));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, view.phase);
    TEST_ASSERT_EQUAL_UINT8(0u, view.hours_left);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, view.new_zero.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(ZC_OLD_MQ5, view.old_zero.raw[CONFIG_CH_MQ5]);
}

/** @brief A start 30 min before the 32-bit millisecond timer wraps. */
#define ZC_WRAP_START_MS 0xFFE488C0u

/* @verifies REQ-CAL-002 REQ-CAL-005 */
static void test_zerocal_run_and_decision_hold_across_the_timer_wrap(void)
{
    uint32_t end_ms = ZC_WRAP_START_MS;
    zerocal_view_t view;

    end_ms += ZEROCAL_RUN_MS;   /* Wraps past 0: unsigned arithmetic. */
    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_WRAP_START_MS);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE, zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, 0u).event);   /* Just after the wrap. */
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, 0u, &view));
    TEST_ASSERT_EQUAL_UINT8(ZEROCAL_RUN_HOURS, view.hours_left);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE, zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, end_ms - 1u).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, end_ms).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, end_ms + ZEROCAL_DECISION_MS - 1u).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_TIMEOUT,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, end_ms + ZEROCAL_DECISION_MS).event);
}

/* @verifies REQ-CAL-003 */
static void test_zerocal_init_sets_every_offset_whatever_the_memory_held(void)
{
    zerocal_view_t view;

    (void)memset(&s_box.cal, 0xA5, sizeof(s_box.cal));
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_init(&s_box.cal));
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_view(&s_box.cal, 0u, &view));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, view.phase);
    TEST_ASSERT_EQUAL_UINT16(0u, view.old_zero.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(0u, view.old_zero.raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_UINT16(ZEROCAL_NO_VALUE, view.new_zero.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(ZEROCAL_NO_VALUE, view.new_zero.raw[CONFIG_CH_MQ2]);
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_new_run_forgets_the_lowest_values_of_the_last_one(void)
{
    zerocal_result_t result;

    /* First run refused (MQ-2 too low), with low values on both channels. */
    result = zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5, 0u);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_REFUSED, result.event);
    /* Second run higher on both: its own values, not the last ones. */
    result = zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5 + 2u, ZC_NEW_MQ2 + 1u);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, result.event);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5 + 2u, result.measured.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ2 + 1u, result.measured.raw[CONFIG_CH_MQ2]);
}

/* @verifies REQ-CAL-005 */
static void test_zerocal_accept_at_10_min_is_refused_even_before_the_step_that_ends_the_decision(void)
{
    zerocal_zeros_t stored;

    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, zc_full_run(ZC_OLD_MQ5, ZC_OLD_MQ2, ZC_NEW_MQ5, ZC_NEW_MQ2).event);
    TEST_ASSERT_EQUAL_INT(GG_ERR_TIMEOUT, zerocal_accept(&s_box.cal, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS, &stored));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, zc_phase());   /* Unchanged: the step logs the timeout. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_TIMEOUT,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS + ZEROCAL_DECISION_MS).event);
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_sample_stamped_before_the_start_is_ignored(void)
{
    zerocal_result_t result;

    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, ZEROCAL_HOUR_MS);
    /* 5 ms before the start: a huge unsigned difference, never the end of the run. */
    result = zc_step(ZC_NEW_MQ5 - 20u, ZC_NEW_MQ2 - 20u, true, ZEROCAL_HOUR_MS - 5u);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE, result.event);
    TEST_ASSERT_EQUAL_UINT8(0u, result.channel);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, zc_phase());
    /* Nor kept: the run ends with the values sampled after the start. */
    result = zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_HOUR_MS + ZEROCAL_RUN_MS);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, result.event);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, result.measured.raw[CONFIG_CH_MQ5]);
    /* Same in the decision: a step stamped before it is no timeout. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_HOUR_MS + ZEROCAL_RUN_MS + ZEROCAL_PAST_MS).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE,
                          zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_HOUR_MS + ZEROCAL_RUN_MS - 5u).event);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, zc_phase());
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_sample_exactly_half_the_timer_range_after_the_start_is_taken_as_before_it(void)
{
    zerocal_result_t result;

    zc_start(ZC_OLD_MQ5, ZC_OLD_MQ2, 0u);
    result = zc_step(ZC_NEW_MQ5 - 20u, ZC_NEW_MQ2 - 20u, true, ZEROCAL_PAST_MS);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_NONE, result.event);   /* Not the end of the run, */
    result = zc_step(ZC_NEW_MQ5, ZC_NEW_MQ2, true, ZEROCAL_RUN_MS);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_EVENT_READY, result.event);
    TEST_ASSERT_EQUAL_UINT16(ZC_NEW_MQ5, result.measured.raw[CONFIG_CH_MQ5]);   /* and not kept. */
}

/* @verifies REQ-CAL-001 */
static void test_zerocal_start_with_an_offset_above_its_ceiling_is_refused(void)
{
    zerocal_zeros_t old_zero;

    old_zero.raw[CONFIG_CH_MQ5] = CONFIG_ZERO_MQ5_MAX;
    old_zero.raw[CONFIG_CH_MQ5] += 1u;
    old_zero.raw[CONFIG_CH_MQ2] = ZC_OLD_MQ2;
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_start(&s_box.cal, &old_zero, 0u));
    old_zero.raw[CONFIG_CH_MQ5] = ZC_OLD_MQ5;
    old_zero.raw[CONFIG_CH_MQ2] = CONFIG_ZERO_MQ2_MAX;
    old_zero.raw[CONFIG_CH_MQ2] += 1u;
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_start(&s_box.cal, &old_zero, 0u));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
    old_zero.raw[CONFIG_CH_MQ5] = CONFIG_ZERO_MQ5_MAX;
    old_zero.raw[CONFIG_CH_MQ2] = CONFIG_ZERO_MQ2_MAX;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerocal_start(&s_box.cal, &old_zero, 0u));
}

/* @verifies REQ-CAL-002 */
static void test_zerocal_unknown_phase_is_an_error_never_ignored(void)
{
    zerocal_sample_t sample;
    zerocal_result_t result;

    (void)memset(&sample, 0, sizeof(sample));
    (void)memset(&s_box.cal.phase, 0x5A, sizeof(s_box.cal.phase));
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, zerocal_step(&s_box.cal, &sample, &result));
}

/* @verifies REQ-NFR-002 */
static void test_zerocal_null_arguments_are_rejected(void)
{
    zerocal_zeros_t zeros;
    zerocal_sample_t sample;
    zerocal_result_t result;
    zerocal_view_t view;

    zeros.raw[CONFIG_CH_MQ5] = ZC_OLD_MQ5;
    zeros.raw[CONFIG_CH_MQ2] = ZC_OLD_MQ2;
    sample.filtered_raw[CONFIG_CH_MQ5] = ZC_NEW_MQ5;
    sample.filtered_raw[CONFIG_CH_MQ2] = ZC_NEW_MQ2;
    sample.usable[CONFIG_CH_MQ5] = true;
    sample.usable[CONFIG_CH_MQ2] = true;
    sample.now_ms = 0u;
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_init(NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_start(NULL, &zeros, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_start(&s_box.cal, NULL, 0u));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, zc_phase());
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_cancel(NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_step(NULL, &sample, &result));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_step(&s_box.cal, NULL, &result));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_step(&s_box.cal, &sample, NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_accept(NULL, 0u, &zeros));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_accept(&s_box.cal, 0u, NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_view(NULL, 0u, &view));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerocal_view(&s_box.cal, 0u, NULL));
}

// DEV-03: Unity runner entry point, called by the test harness; MISRA 8.6 does not apply.
// cppcheck-suppress misra-c2012-8.6
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_zerocal_clean_run_is_ready_at_72_h_with_the_lowest_values);
    RUN_TEST(test_zerocal_keeps_the_lowest_value_of_each_channel_on_its_own);
    RUN_TEST(test_zerocal_unusable_samples_are_never_kept);
    RUN_TEST(test_zerocal_without_a_start_nothing_ever_happens);
    RUN_TEST(test_zerocal_start_while_running_or_deciding_is_refused_and_keeps_the_first_start);
    RUN_TEST(test_zerocal_accept_outside_the_decision_is_refused);
    RUN_TEST(test_zerocal_decision_times_out_at_10_min_not_before);
    RUN_TEST(test_zerocal_accept_in_the_last_millisecond_of_the_decision_is_taken);
    RUN_TEST(test_zerocal_cancel_returns_to_idle_and_nothing_follows);
    RUN_TEST(test_zerocal_change_of_30_is_accepted_and_31_refused_both_ways_on_the_mq5);
    RUN_TEST(test_zerocal_change_of_30_is_accepted_and_31_refused_both_ways_on_the_mq2);
    RUN_TEST(test_zerocal_ceilings_160_and_80_are_accepted_161_and_81_refused);
    RUN_TEST(test_zerocal_slow_leak_on_the_mq2_is_refused_and_the_mq5_with_it);
    RUN_TEST(test_zerocal_both_channels_refused_report_the_mq5_first);
    RUN_TEST(test_zerocal_channel_without_a_usable_sample_is_refused);
    RUN_TEST(test_zerocal_offsets_near_0_and_near_1023_never_wrap);
    RUN_TEST(test_zerocal_view_gives_the_hours_left_rounded_up_and_the_offsets);
    RUN_TEST(test_zerocal_run_and_decision_hold_across_the_timer_wrap);
    RUN_TEST(test_zerocal_init_sets_every_offset_whatever_the_memory_held);
    RUN_TEST(test_zerocal_new_run_forgets_the_lowest_values_of_the_last_one);
    RUN_TEST(test_zerocal_accept_at_10_min_is_refused_even_before_the_step_that_ends_the_decision);
    RUN_TEST(test_zerocal_sample_stamped_before_the_start_is_ignored);
    RUN_TEST(test_zerocal_sample_exactly_half_the_timer_range_after_the_start_is_taken_as_before_it);
    RUN_TEST(test_zerocal_start_with_an_offset_above_its_ceiling_is_refused);
    RUN_TEST(test_zerocal_unknown_phase_is_an_error_never_ignored);
    RUN_TEST(test_zerocal_null_arguments_are_rejected);
    return UNITY_END();
}
