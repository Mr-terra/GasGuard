/* Unit tests for services/zerowatch: a filtered value more than 5 LSB under its zero for 1 h (REQ-FUN-007). */
#include "unity.h"
#include "common/gg_types/gg_types.h"
#include "services/zerowatch/zerowatch.h"

#include <stdbool.h>
#include <stdint.h>

/* DEV-03: Unity hooks, called by the framework; MISRA 8.6 and unusedFunction do not apply. */
// cppcheck-suppress misra-c2012-8.6
void setUp(void);
// cppcheck-suppress misra-c2012-8.6
void tearDown(void);

/** @brief Zero offset used by most tests: the MQ-5 bench value. */
#define ZW_ZERO 111u
/** @brief Filtered value 6 LSB under the zero (more than 5: counts) and 5 under (does not). */
#define ZW_BELOW_6 105u
#define ZW_BELOW_5 106u
/** @brief Step between two samples in the long runs; the module is timed, not counted. */
#define ZW_STEP_MS 1000u
/** @brief One minute, in milliseconds. */
#define ZW_MIN_MS 60000u

static zerowatch_t s_watch;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_init(&s_watch));
}

void tearDown(void) {}

/** @brief One sample; returns true when it reports the event, and the lowest value then. */
static bool step_one(uint16_t filtered, uint16_t zero, bool usable, uint32_t now_ms, uint16_t *lowest)
{
    zerowatch_sample_t sample;
    bool event = false;

    sample.filtered_raw = filtered;
    sample.zero_raw = zero;
    sample.usable = usable;
    sample.now_ms = now_ms;
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_step(&s_watch, &sample, &event, lowest));
    return event;
}

/**
 * @brief Samples of one value every ZW_STEP_MS from from_ms up to, and including, to_ms.
 * @return The number of events reported.
 */
static uint8_t zw_run(uint16_t filtered, uint16_t zero, uint32_t from_ms, uint32_t to_ms, uint16_t *lowest)
{
    uint8_t events = 0u;
    uint32_t t = from_ms;
    bool more = true;

    while (more) {
        if (step_one(filtered, zero, true, t, lowest)) {
            events++;
        }
        more = (t < to_ms);
        t += ZW_STEP_MS;
    }
    return events;
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_six_lsb_under_the_zero_for_one_hour_reports_once(void)
{
    uint16_t lowest = 0u;

    TEST_ASSERT_EQUAL_UINT32(5u, ZEROWATCH_MARGIN_LSB);
    TEST_ASSERT_EQUAL_UINT32(3600000u, ZEROWATCH_HOLD_MS);
    TEST_ASSERT_EQUAL_UINT8(1u, zw_run(ZW_BELOW_6, ZW_ZERO, 0u, ZEROWATCH_HOLD_MS, &lowest));
    TEST_ASSERT_EQUAL_UINT16(ZW_BELOW_6, lowest);
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_five_lsb_under_the_zero_never_reports(void)
{
    uint16_t lowest = 0u;

    /* Limit: exactly 5 LSB under is not "more than 5". */
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_BELOW_5, ZW_ZERO, 0u, 2u * ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_at_or_above_the_zero_never_reports(void)
{
    uint16_t lowest = 0u;

    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_ZERO, ZW_ZERO, 0u, 2u * ZEROWATCH_HOLD_MS, &lowest));
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(1023u, ZW_ZERO, 0u, 2u * ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_reports_at_one_hour_not_one_sample_before(void)
{
    uint16_t lowest = 0u;

    /* Limit: 59 min 59.9 s under the zero is not enough, 1 h is. */
    TEST_ASSERT_FALSE(step_one(ZW_BELOW_6, ZW_ZERO, true, 0u, &lowest));
    TEST_ASSERT_FALSE(step_one(ZW_BELOW_6, ZW_ZERO, true, ZEROWATCH_HOLD_MS - 100u, &lowest));
    TEST_ASSERT_TRUE(step_one(ZW_BELOW_6, ZW_ZERO, true, ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_single_sample_or_short_dips_never_report(void)
{
    uint16_t lowest = 0u;
    uint8_t events = 0u;
    uint32_t t = 0u;
    uint8_t dip;

    /* False positive: one sample under the zero, then clean air. */
    TEST_ASSERT_FALSE(step_one(0u, ZW_ZERO, true, 0u, &lowest));
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_ZERO, ZW_ZERO, ZW_STEP_MS, 2u * ZEROWATCH_HOLD_MS, &lowest));

    /* Dips of 30 minutes, each followed by one sample back at the zero, for 3 h. */
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_init(&s_watch));
    for (dip = 0u; dip < 6u; dip++) {
        events = (uint8_t)(events + zw_run(ZW_BELOW_6, ZW_ZERO, t, t + (30u * ZW_MIN_MS), &lowest));
        t += (30u * ZW_MIN_MS) + ZW_STEP_MS;
        TEST_ASSERT_FALSE(step_one(ZW_ZERO, ZW_ZERO, true, t, &lowest));
        t += ZW_STEP_MS;
    }
    TEST_ASSERT_EQUAL_UINT8(0u, events);
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_dip_that_returns_at_59_min_reports_one_hour_after_it_drops_again(void)
{
    uint16_t lowest = 0u;
    uint32_t again = (59u * ZW_MIN_MS) + ZW_STEP_MS;

    /* False negative: the hour restarts when the value comes back, then a full hour still reports. */
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_BELOW_6, ZW_ZERO, 0u, 59u * ZW_MIN_MS, &lowest));
    TEST_ASSERT_FALSE(step_one(ZW_ZERO, ZW_ZERO, true, again, &lowest));
    again += ZW_STEP_MS;
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_BELOW_6, ZW_ZERO, again, again + ZEROWATCH_HOLD_MS - ZW_STEP_MS, &lowest));
    TEST_ASSERT_TRUE(step_one(ZW_BELOW_6, ZW_ZERO, true, again + ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_reports_once_per_boot_and_init_arms_it_again(void)
{
    uint16_t lowest = 0u;

    uint32_t back = 3u * ZEROWATCH_HOLD_MS;
    uint32_t until = 5u * ZEROWATCH_HOLD_MS;

    TEST_ASSERT_EQUAL_UINT8(1u, zw_run(ZW_BELOW_6, ZW_ZERO, 0u, back, &lowest));
    /* Back at the zero, then under it again for two hours: still no second event. */
    back += ZW_STEP_MS;
    TEST_ASSERT_FALSE(step_one(ZW_ZERO, ZW_ZERO, true, back, &lowest));
    back += ZW_STEP_MS;
    until += back;
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_BELOW_6, ZW_ZERO, back, until, &lowest));
    /* A new boot (init) watches again. */
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_init(&s_watch));
    TEST_ASSERT_EQUAL_UINT8(1u, zw_run(ZW_BELOW_6, ZW_ZERO, 0u, ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_unusable_sample_restarts_the_hour(void)
{
    uint16_t lowest = 0u;
    uint32_t restart = (50u * ZW_MIN_MS) + ZW_STEP_MS;

    /* A channel out for an open circuit reads near 0, under any zero: such a sample
     * never counts, and the hour starts again after it. */
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_BELOW_6, ZW_ZERO, 0u, 50u * ZW_MIN_MS, &lowest));
    TEST_ASSERT_FALSE(step_one(0u, ZW_ZERO, false, restart, &lowest));
    restart += ZW_STEP_MS;
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(ZW_BELOW_6, ZW_ZERO, restart, restart + ZEROWATCH_HOLD_MS - ZW_STEP_MS, &lowest));
    TEST_ASSERT_TRUE(step_one(ZW_BELOW_6, ZW_ZERO, true, restart + ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_unusable_samples_alone_never_report(void)
{
    uint16_t lowest = 0u;
    uint32_t t;
    uint8_t events = 0u;

    for (t = 0u; t <= (2u * ZEROWATCH_HOLD_MS); t += ZW_STEP_MS) {
        if (step_one(0u, ZW_ZERO, false, t, &lowest)) {
            events++;
        }
    }
    TEST_ASSERT_EQUAL_UINT8(0u, events);
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_reports_the_lowest_value_of_the_hour(void)
{
    uint16_t lowest = 0u;

    TEST_ASSERT_FALSE(step_one(100u, ZW_ZERO, true, 0u, &lowest));
    TEST_ASSERT_FALSE(step_one(93u, ZW_ZERO, true, 10u * ZW_MIN_MS, &lowest));
    TEST_ASSERT_FALSE(step_one(104u, ZW_ZERO, true, 20u * ZW_MIN_MS, &lowest));
    TEST_ASSERT_FALSE(step_one(99u, ZW_ZERO, true, 30u * ZW_MIN_MS, &lowest));
    TEST_ASSERT_TRUE(step_one(102u, ZW_ZERO, true, ZEROWATCH_HOLD_MS, &lowest));
    TEST_ASSERT_EQUAL_UINT16(93u, lowest);
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_lowest_value_is_left_unchanged_without_an_event(void)
{
    uint16_t lowest = 777u;

    TEST_ASSERT_FALSE(step_one(ZW_BELOW_6, ZW_ZERO, true, 0u, &lowest));
    TEST_ASSERT_EQUAL_UINT16(777u, lowest);
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_zero_offsets_near_zero_never_underflow(void)
{
    uint16_t lowest = 0u;

    /* Limits: with a zero of 5 or less nothing can be more than 5 under it. */
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(0u, 0u, 0u, 2u * ZEROWATCH_HOLD_MS, &lowest));
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_init(&s_watch));
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(0u, 5u, 0u, 2u * ZEROWATCH_HOLD_MS, &lowest));
    /* A zero of 6 and a reading of 0: 6 under, it counts. */
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_init(&s_watch));
    TEST_ASSERT_EQUAL_UINT8(1u, zw_run(0u, 6u, 0u, ZEROWATCH_HOLD_MS, &lowest));
    TEST_ASSERT_EQUAL_UINT16(0u, lowest);
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_largest_values_never_overflow(void)
{
    uint16_t lowest = 0u;

    /* Limits: a zero and a reading at the top of the type. */
    TEST_ASSERT_EQUAL_UINT8(0u, zw_run(UINT16_MAX, UINT16_MAX, 0u, 2u * ZEROWATCH_HOLD_MS, &lowest));
    TEST_ASSERT_EQUAL_INT(GG_OK, zerowatch_init(&s_watch));
    TEST_ASSERT_EQUAL_UINT8(1u, zw_run((uint16_t)(UINT16_MAX - 6u), UINT16_MAX, 0u, ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 */
static void test_zerowatch_hour_holds_across_the_timer_wrap(void)
{
    uint16_t lowest = 0u;
    uint32_t start = UINT32_MAX - (10u * ZW_MIN_MS);

    TEST_ASSERT_FALSE(step_one(ZW_BELOW_6, ZW_ZERO, true, start, &lowest));
    TEST_ASSERT_FALSE(step_one(ZW_BELOW_6, ZW_ZERO, true, start + ZEROWATCH_HOLD_MS - 100u, &lowest));
    TEST_ASSERT_TRUE(step_one(ZW_BELOW_6, ZW_ZERO, true, start + ZEROWATCH_HOLD_MS, &lowest));
}

/* @verifies REQ-FUN-007 REQ-NFR-002 */
static void test_zerowatch_null_arguments_are_rejected(void)
{
    zerowatch_sample_t sample = { .filtered_raw = ZW_BELOW_6, .zero_raw = ZW_ZERO, .usable = true, .now_ms = 0u };
    bool event = false;
    uint16_t lowest = 0u;

    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerowatch_init(NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerowatch_step(NULL, &sample, &event, &lowest));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerowatch_step(&s_watch, NULL, &event, &lowest));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerowatch_step(&s_watch, &sample, NULL, &lowest));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, zerowatch_step(&s_watch, &sample, &event, NULL));
}

// DEV-03: Unity runner entry point, called by the test harness; MISRA 8.6 does not apply.
// cppcheck-suppress misra-c2012-8.6
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_zerowatch_six_lsb_under_the_zero_for_one_hour_reports_once);
    RUN_TEST(test_zerowatch_five_lsb_under_the_zero_never_reports);
    RUN_TEST(test_zerowatch_at_or_above_the_zero_never_reports);
    RUN_TEST(test_zerowatch_reports_at_one_hour_not_one_sample_before);
    RUN_TEST(test_zerowatch_single_sample_or_short_dips_never_report);
    RUN_TEST(test_zerowatch_dip_that_returns_at_59_min_reports_one_hour_after_it_drops_again);
    RUN_TEST(test_zerowatch_reports_once_per_boot_and_init_arms_it_again);
    RUN_TEST(test_zerowatch_unusable_sample_restarts_the_hour);
    RUN_TEST(test_zerowatch_unusable_samples_alone_never_report);
    RUN_TEST(test_zerowatch_reports_the_lowest_value_of_the_hour);
    RUN_TEST(test_zerowatch_lowest_value_is_left_unchanged_without_an_event);
    RUN_TEST(test_zerowatch_zero_offsets_near_zero_never_underflow);
    RUN_TEST(test_zerowatch_largest_values_never_overflow);
    RUN_TEST(test_zerowatch_hour_holds_across_the_timer_wrap);
    RUN_TEST(test_zerowatch_null_arguments_are_rejected);
    return UNITY_END();
}
