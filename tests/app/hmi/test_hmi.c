/* Unit tests for app/hmi: press classification, silence, buzzer patterns, functional test (REQ-HMI-*). */
#include "unity.h"
#include "common/gg_types/gg_types.h"
#include "app/detector/detector.h"
#include "app/hmi/hmi.h"

#include <stdbool.h>
#include <stdint.h>

/* DEV-03: Unity hooks, called by the framework; MISRA 8.6 and unusedFunction do not apply. */
// cppcheck-suppress misra-c2012-8.6
void setUp(void);
// cppcheck-suppress misra-c2012-8.6
void tearDown(void);

void setUp(void) {}

void tearDown(void) {}

/* @verifies REQ-HMI-004 */
static void test_hmi_press_shorter_than_one_second_is_a_short_press(void)
{
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_LONG;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 1000u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, false, 1500u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_SHORT, event);
}

/* @verifies REQ-HMI-004 */
static void test_hmi_press_between_one_and_three_seconds_is_neither(void)
{
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_LONG;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 0u, &event));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, false, 2000u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
}

/* @verifies REQ-HMI-005 */
static void test_hmi_press_held_for_three_seconds_is_a_long_press_fired_once(void)
{
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_NONE;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 0u, &event));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 2999u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 3000u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_LONG, event);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 3500u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, false, 4000u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
}

/* @verifies REQ-NFR-002 */
static void test_hmi_press_rejects_null(void)
{
    hmi_press_event_t event = HMI_PRESS_NONE;

    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_press_init(NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_press_step(NULL, true, 0u, &event));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_ack_silences_alarm_1_buzzer_until_the_state_changes(void)
{
    hmi_silence_t silence;
    bool on = true;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_1, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 0u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 600000u, &on));
    TEST_ASSERT_FALSE(on);
}

/* @verifies REQ-HMI-004 */
static void test_hmi_alarm_2_silence_expires_after_60_seconds(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 0u));
    /* 59.999 s after the ack: silenced, even at a phase where the buzzer would sound. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, 59999u, &on));
    TEST_ASSERT_FALSE(on);
    /* At 60 s the silence is over: the 4 Hz pattern sounds again (phase 0 is on). */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, 60000u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-004 */
static void test_hmi_silence_granted_in_alarm_1_does_not_carry_into_alarm_2(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_1, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, 0u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-004 */
static void test_hmi_ack_outside_an_alarm_does_nothing(void)
{
    hmi_silence_t silence;
    bool on = true;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_NORMAL, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_NORMAL, &silence, 0u, &on));
    TEST_ASSERT_FALSE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_alarm_1_pattern_is_1_hz(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 0u, &on));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 500u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 1000u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_alarm_2_pattern_is_4_hz(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, 0u, &on));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, 125u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, 250u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_fault_beeps_once_every_five_seconds_and_cannot_be_silenced(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_FAULT, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_FAULT, &silence, 0u, &on));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_FAULT, &silence, 200u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_FAULT, &silence, 4999u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_FAULT, &silence, 5000u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_quiet_states_keep_the_buzzer_off(void)
{
    hmi_silence_t silence;
    bool on = true;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_WARMUP, &silence, 0u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_NORMAL, &silence, 0u, &on));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_MAINTENANCE, &silence, 0u, &on));
    TEST_ASSERT_FALSE(on);
}

/* @verifies REQ-HMI-006 */
static void test_hmi_functional_test_runs_buzzer_colours_and_relay_then_ends(void)
{
    hmi_test_out_t out;
    bool running = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(0u, &out, &running));
    TEST_ASSERT_TRUE(running);
    TEST_ASSERT_TRUE(out.buzzer);
    TEST_ASSERT_EQUAL_UINT8(0xFFu, out.red);
    TEST_ASSERT_EQUAL_UINT8(0u, out.green);
    TEST_ASSERT_TRUE(out.relay_energised);

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(1000u, &out, &running));
    TEST_ASSERT_EQUAL_UINT8(0u, out.red);
    TEST_ASSERT_EQUAL_UINT8(0xFFu, out.green);

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(4000u, &out, &running));
    TEST_ASSERT_FALSE(out.relay_energised);

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(5000u, &out, &running));
    TEST_ASSERT_TRUE(out.relay_energised);

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(6000u, &out, &running));
    TEST_ASSERT_FALSE(running);
}

/* @verifies REQ-NFR-002 */
static void test_hmi_null_arguments_are_rejected(void)
{
    hmi_silence_t silence;
    bool on = false;
    hmi_test_out_t out;
    bool running = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_silence_init(NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_acknowledge(DET_STATE_ALARM_1, NULL, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 0u, NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_buzzer_on(DET_STATE_ALARM_1, NULL, 0u, &on));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_test_outputs(0u, NULL, &running));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_test_outputs(0u, &out, NULL));
}

/* @verifies REQ-HMI-001 */
static void test_hmi_format_lel_puts_the_tenth_after_the_point(void)
{
    char text[HMI_LEL_TEXT_MAX];

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(123, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("12.3 %LEL", text);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(5, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("0.5 %LEL", text);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(1000, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("100.0 %LEL", text);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(32767, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("3276.7 %LEL", text);
}

/* @verifies REQ-HMI-001 */
static void test_hmi_format_lel_shows_negative_values_as_zero(void)
{
    char text[HMI_LEL_TEXT_MAX];

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(-5, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("0.0 %LEL", text);
}

/* @verifies REQ-NFR-002 */
static void test_hmi_format_lel_rejects_small_buffer_and_null(void)
{
    char text[HMI_LEL_TEXT_MAX];

    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, hmi_format_lel(1, text, HMI_LEL_TEXT_MAX - 1u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_format_lel(1, NULL, HMI_LEL_TEXT_MAX));
}

/** @brief Press at 0 ms, release at @p release_ms; return the event of the release. */
static hmi_press_event_t press_for(uint32_t release_ms)
{
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_NONE;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 0u, &event));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, false, release_ms, &event));
    return event;
}

/* @verifies REQ-HMI-004 */
static void test_hmi_short_press_ends_at_999_ms(void)
{
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_SHORT, press_for(HMI_SHORT_PRESS_MAX_MS - 1u));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, press_for(HMI_SHORT_PRESS_MAX_MS));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_release_without_a_press_is_no_event(void)
{
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_SHORT;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, false, 100u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_press_step(&press, true, 0u, NULL));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_short_press_across_the_clock_wrap_is_still_short(void)
{
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_NONE;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, UINT32_MAX - 100u, &event));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, false, 300u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_SHORT, event);
}

/* @verifies REQ-HMI-004 */
static void test_hmi_ack_in_warmup_or_maintenance_silences_nothing_later(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_WARMUP, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_MAINTENANCE, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 0u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_alarm_1_beep_lasts_exactly_half_a_second(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, HMI_ALARM_1_ON_MS - 1u, &on));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, HMI_ALARM_1_PERIOD_MS - 1u, &on));
    TEST_ASSERT_FALSE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_alarm_2_beep_lasts_exactly_125_ms(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, HMI_ALARM_2_ON_MS - 1u, &on));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, &silence, HMI_ALARM_2_PERIOD_MS - 1u, &on));
    TEST_ASSERT_FALSE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_fault_beep_lasts_exactly_200_ms(void)
{
    hmi_silence_t silence;
    bool on = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_FAULT, &silence, HMI_FAULT_BEEP_MS - 1u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_patterns_keep_their_rhythm_across_the_clock_wrap(void)
{
    hmi_silence_t silence;
    bool on = true;

    /* UINT32_MAX % 1000 = 295: on phase. After the wrap, 0 is on too, so the rhythm
     * goes on (one beep of 705 ms at worst, once every 49 days). */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, UINT32_MAX, &on));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 0u, &on));
    TEST_ASSERT_TRUE(on);
}

/* @verifies REQ-HMI-006 */
static void test_hmi_functional_test_runs_until_its_last_millisecond(void)
{
    hmi_test_out_t out;
    bool running = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(HMI_TEST_TOTAL_MS - 1u, &out, &running));
    TEST_ASSERT_TRUE(running);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(UINT32_MAX, &out, &running));
    TEST_ASSERT_FALSE(running);
}

/* @verifies REQ-HMI-006 */
static void test_hmi_functional_test_releases_the_relay_for_exactly_one_step(void)
{
    hmi_test_out_t out;
    bool running = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs((4u * HMI_TEST_STEP_MS) - 1u, &out, &running));
    TEST_ASSERT_TRUE(out.relay_energised);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs((5u * HMI_TEST_STEP_MS) - 1u, &out, &running));
    TEST_ASSERT_FALSE(out.relay_energised);
}

/* @verifies REQ-HMI-001 */
static void test_hmi_format_lel_small_values_and_whole_numbers(void)
{
    char text[HMI_LEL_TEXT_MAX];

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(0, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("0.0 %LEL", text);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(9, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("0.9 %LEL", text);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(10, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("1.0 %LEL", text);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(INT16_MIN, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("0.0 %LEL", text);
}

/** @brief Buzzer level in ALARM_2 at a time on the "on" phase of the 4 Hz pattern. */
static bool alarm_2_sounds_at(const hmi_silence_t *silence, uint32_t now_ms)
{
    bool on = false;

    TEST_ASSERT_EQUAL_UINT32(0u, now_ms % HMI_ALARM_2_PERIOD_MS);   /* "On" phase without a silence. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_2, silence, now_ms, &on));
    return on;
}

/* @verifies REQ-HMI-004 */
static void test_hmi_second_press_in_alarm_2_does_not_extend_the_silence(void)
{
    hmi_silence_t silence;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 50000u));
    TEST_ASSERT_FALSE(alarm_2_sounds_at(&silence, 59750u));
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 60000u));   /* 60 s after the first press. */
}

/* @verifies REQ-HMI-004 */
static void test_hmi_press_after_the_60_s_of_alarm_2_has_no_effect(void)
{
    hmi_silence_t silence;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 70000u));
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 70000u));
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 100000u));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_pressing_every_ten_seconds_cannot_keep_alarm_2_quiet(void)
{
    hmi_silence_t silence;
    uint32_t t;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    for (t = 0u; t <= 300000u; t += 10000u) {
        TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, t));
    }
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 300000u));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_last_press_before_the_end_of_the_60_s_adds_nothing(void)
{
    hmi_silence_t silence;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, HMI_ALARM_2_SILENCE_MAX_MS - 1u));
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, HMI_ALARM_2_SILENCE_MAX_MS));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_new_alarm_2_episode_gets_its_own_60_s(void)
{
    hmi_silence_t silence;

    /* The firmware resets the silence at every change of state: after an
     * ALARM_2 reset, a new ALARM_2 can be silenced for 60 s again. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 100000u));
    TEST_ASSERT_FALSE(alarm_2_sounds_at(&silence, 150000u));
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 160000u));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_alarm_1_silence_after_an_alarm_1_press_is_not_limited(void)
{
    hmi_silence_t silence;
    bool on = true;

    /* Pressing again in ALARM_1 keeps it quiet: only ALARM_2 has the 60 s limit. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_1, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_1, &silence, 90000u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on(DET_STATE_ALARM_1, &silence, 600000u, &on));
    TEST_ASSERT_FALSE(on);
}

/* @verifies REQ-HMI-004 */
static void test_hmi_alarm_2_silence_budget_across_the_clock_wrap(void)
{
    hmi_silence_t silence;
    const uint32_t first = UINT32_MAX - 9999u;   /* 10 s before the wrap. */

    /* First press 10 s before the wrap, second press after it: the silence
     * still ends 60 s after the first press, at 49 999 ms after the wrap... */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, first));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 20000u));
    TEST_ASSERT_FALSE(alarm_2_sounds_at(&silence, 49750u));
    /* ...so at 50 000 ms after the wrap (60 000 ms after the first press) it sounds. */
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 50000u));
}

/* @verifies REQ-HMI-004 */
static void test_hmi_alarm_1_silence_does_not_use_up_the_alarm_2_budget(void)
{
    hmi_silence_t silence;

    /* Silenced in ALARM_1, then a press in ALARM_2 (even without a reset of the
     * silence in between): ALARM_2 gets its full 60 s from that press. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_1, &silence, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_acknowledge(DET_STATE_ALARM_2, &silence, 100000u));
    TEST_ASSERT_FALSE(alarm_2_sounds_at(&silence, 159750u));
    TEST_ASSERT_TRUE(alarm_2_sounds_at(&silence, 160000u));
}

/** @brief Check the three backlight levels of one functional test step. */
static void assert_test_colour(uint32_t elapsed_ms, uint8_t red, uint8_t green, uint8_t blue)
{
    hmi_test_out_t out;
    bool running = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_test_outputs(elapsed_ms, &out, &running));
    TEST_ASSERT_EQUAL_UINT8(red, out.red);
    TEST_ASSERT_EQUAL_UINT8(green, out.green);
    TEST_ASSERT_EQUAL_UINT8(blue, out.blue);
}

/* @verifies REQ-HMI-006 */
static void test_hmi_functional_test_shows_red_green_blue_yellow_then_off(void)
{
    /* Each step lights only its own colour: the other channels are off. */
    assert_test_colour(0u, 0xFFu, 0u, 0u);
    assert_test_colour(HMI_TEST_STEP_MS, 0u, 0xFFu, 0u);
    assert_test_colour(2u * HMI_TEST_STEP_MS, 0u, 0u, 0xFFu);
    assert_test_colour(3u * HMI_TEST_STEP_MS, 0xFFu, 0xFFu, 0u);
    assert_test_colour(4u * HMI_TEST_STEP_MS, 0u, 0u, 0u);
    assert_test_colour(5u * HMI_TEST_STEP_MS, 0u, 0u, 0u);
}

/* @verifies REQ-HMI-005 */
static void test_hmi_long_press_is_timed_from_its_own_start(void)
{
    /* A press that starts late in the uptime: 3 s from its start, not from boot. */
    hmi_press_t press;
    hmi_press_event_t event = HMI_PRESS_LONG;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_init(&press));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 10000u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 12999u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_NONE, event);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_press_step(&press, true, 13000u, &event));
    TEST_ASSERT_EQUAL_INT(HMI_PRESS_LONG, event);
}

/* @verifies REQ-HMI-001 REQ-NFR-002 */
static void test_hmi_format_lel_writes_nothing_after_its_terminator(void)
{
    /* The longest text fills HMI_LEL_TEXT_MAX bytes exactly; the byte after it is untouched. */
    char text[HMI_LEL_TEXT_MAX + 1u];

    text[HMI_LEL_TEXT_MAX] = 'X';
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_format_lel(INT16_MAX, text, HMI_LEL_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("3276.7 %LEL", text);
    TEST_ASSERT_EQUAL_CHAR('X', text[HMI_LEL_TEXT_MAX]);
}

/* @verifies REQ-HMI-003 */
static void test_hmi_unknown_state_sounds_the_buzzer_continuously(void)
{
    /* Fail-safe: a corrupted state value gives a steady tone, never silence. */
    hmi_silence_t silence;
    bool on = false;
    uint32_t t;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_silence_init(&silence));
    for (t = 0u; t < 100u; t++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, hmi_buzzer_on((detector_state_t)99, &silence, t, &on));
        TEST_ASSERT_TRUE(on);
    }
}

/* --- First row of the LCD (REQ-HMI-001, REQ-HMI-011, REQ-ALM-007, REQ-HMI-006) --- */

/** @brief Text of the first row for these inputs; the call must succeed. */
static const char *row_of(detector_state_t state, bool test, bool extended, bool recal)
{
    static char text[HMI_ROW_TEXT_MAX];
    hmi_row_t row;

    row.state = state;
    row.test = test;
    row.extended = extended;
    row.recal = recal;
    row.cal.phase = ZEROCAL_IDLE;
    row.cal.hours_left = 0u;
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_row_text(&row, text, HMI_ROW_TEXT_MAX));
    return text;
}

/* @verifies REQ-HMI-001 */
static void test_hmi_row_shows_each_state(void)
{
    TEST_ASSERT_EQUAL_STRING("WARMUP", row_of(DET_STATE_WARMUP, false, false, false));
    TEST_ASSERT_EQUAL_STRING("NORMAL", row_of(DET_STATE_NORMAL, false, false, false));
    TEST_ASSERT_EQUAL_STRING("ALARM 1", row_of(DET_STATE_ALARM_1, false, false, false));
    TEST_ASSERT_EQUAL_STRING("ALARM 2", row_of(DET_STATE_ALARM_2, false, false, false));
    TEST_ASSERT_EQUAL_STRING("FAULT", row_of(DET_STATE_FAULT, false, false, false));
    TEST_ASSERT_EQUAL_STRING("MAINT", row_of(DET_STATE_MAINTENANCE, false, false, false));
}

/* @verifies REQ-HMI-011 */
static void test_hmi_row_shows_recal_next_to_normal(void)
{
    TEST_ASSERT_EQUAL_STRING("NORMAL RECAL", row_of(DET_STATE_NORMAL, false, false, true));
}

/* @verifies REQ-HMI-011 */
static void test_hmi_row_hides_recal_in_the_alarms_and_in_fault(void)
{
    /* The alarm or the fault is what the operator must read: RECAL never hides it. */
    TEST_ASSERT_EQUAL_STRING("ALARM 1", row_of(DET_STATE_ALARM_1, false, false, true));
    TEST_ASSERT_EQUAL_STRING("ALARM 2", row_of(DET_STATE_ALARM_2, false, false, true));
    TEST_ASSERT_EQUAL_STRING("FAULT", row_of(DET_STATE_FAULT, false, false, true));
}

/* @verifies REQ-HMI-011 */
static void test_hmi_row_shows_recal_only_next_to_normal(void)
{
    /* Near misses: WARMUP and MAINT keep their own text; the functional test shows TEST. */
    TEST_ASSERT_EQUAL_STRING("WARMUP", row_of(DET_STATE_WARMUP, false, false, true));
    TEST_ASSERT_EQUAL_STRING("MAINT", row_of(DET_STATE_MAINTENANCE, false, false, true));
    TEST_ASSERT_EQUAL_STRING("TEST", row_of(DET_STATE_NORMAL, true, false, true));
}

/* @verifies REQ-ALM-007 REQ-HMI-006 */
static void test_hmi_row_shows_the_test_and_the_warm_up_extension(void)
{
    TEST_ASSERT_EQUAL_STRING("TEST", row_of(DET_STATE_NORMAL, true, false, false));
    TEST_ASSERT_EQUAL_STRING("WARMUP +1 MIN", row_of(DET_STATE_WARMUP, false, true, false));
    /* The test wins over the extension, as before. */
    TEST_ASSERT_EQUAL_STRING("TEST", row_of(DET_STATE_WARMUP, true, true, false));
}

/* @verifies REQ-HMI-001 */
static void test_hmi_row_of_an_unknown_state_reads_fault(void)
{
    TEST_ASSERT_EQUAL_STRING("FAULT", row_of((detector_state_t)42, false, false, true));
}

/* @verifies REQ-HMI-001 REQ-NFR-002 */
static void test_hmi_row_rejects_null_and_a_short_buffer(void)
{
    char text[HMI_ROW_TEXT_MAX];
    hmi_row_t row = { .state = DET_STATE_NORMAL, .test = false, .extended = false, .recal = true };

    TEST_ASSERT_EQUAL_UINT32(17u, HMI_ROW_TEXT_MAX);
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_row_text(NULL, text, HMI_ROW_TEXT_MAX));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_row_text(&row, NULL, HMI_ROW_TEXT_MAX));
    TEST_ASSERT_EQUAL_INT(GG_ERR_RANGE, hmi_row_text(&row, text, HMI_ROW_TEXT_MAX - 1u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_row_text(&row, text, HMI_ROW_TEXT_MAX));
    TEST_ASSERT_EQUAL_STRING("NORMAL RECAL", text);
}

/* --- Calibration on the first row (REQ-CAL-002, REQ-CAL-005) --- */

/**
 * @brief Text of the first row during a calibration; the call must succeed.
 * @param state  Detector state.
 * @param test   The functional test is running.
 * @param phase  Phase of the calibration.
 * @param hours  Hours left (RUNNING).
 * @param zeros  Old MQ-5, new MQ-5, old MQ-2, new MQ-2.
 */
static const char *row_cal(detector_state_t state, bool test, zerocal_phase_t phase, uint8_t hours,
                           const uint16_t zeros[4])
{
    static char text[HMI_ROW_TEXT_MAX];
    hmi_row_t row;

    row.state = state;
    row.test = test;
    row.extended = false;
    row.recal = true;   /* The calibration text wins over RECAL. */
    row.cal.phase = phase;
    row.cal.hours_left = hours;
    row.cal.old_zero.raw[CONFIG_CH_MQ5] = zeros[0];
    row.cal.new_zero.raw[CONFIG_CH_MQ5] = zeros[1];
    row.cal.old_zero.raw[CONFIG_CH_MQ2] = zeros[2];
    row.cal.new_zero.raw[CONFIG_CH_MQ2] = zeros[3];
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_row_text(&row, text, HMI_ROW_TEXT_MAX));
    return text;
}

/* @verifies REQ-CAL-002 */
static void test_hmi_row_shows_cal_and_the_hours_left_next_to_normal(void)
{
    static const uint16_t zeros[4] = { 111u, 108u, 35u, 33u };

    TEST_ASSERT_EQUAL_STRING("NORMAL CAL 72H", row_cal(DET_STATE_NORMAL, false, ZEROCAL_RUNNING, 72u, zeros));
    TEST_ASSERT_EQUAL_STRING("NORMAL CAL 9H", row_cal(DET_STATE_NORMAL, false, ZEROCAL_RUNNING, 9u, zeros));
    TEST_ASSERT_EQUAL_STRING("NORMAL CAL 1H", row_cal(DET_STATE_NORMAL, false, ZEROCAL_RUNNING, 1u, zeros));
    TEST_ASSERT_EQUAL_STRING("NORMAL CAL 0H", row_cal(DET_STATE_NORMAL, false, ZEROCAL_RUNNING, 0u, zeros));
}

/* @verifies REQ-CAL-005 */
static void test_hmi_row_shows_the_old_and_new_offsets_during_the_decision(void)
{
    static const uint16_t zeros[4] = { 111u, 108u, 35u, 33u };
    static const uint16_t widest[4] = { 160u, 160u, 80u, 80u };
    static const uint16_t small[4] = { 9u, 0u, 5u, 1u };

    TEST_ASSERT_EQUAL_STRING("Z 111>108 35>33", row_cal(DET_STATE_NORMAL, false, ZEROCAL_DECISION, 0u, zeros));
    TEST_ASSERT_EQUAL_STRING("Z 160>160 80>80", row_cal(DET_STATE_NORMAL, false, ZEROCAL_DECISION, 0u, widest));
    TEST_ASSERT_EQUAL_STRING("Z 9>0 5>1", row_cal(DET_STATE_NORMAL, false, ZEROCAL_DECISION, 0u, small));
}

/* @verifies REQ-CAL-005 REQ-HMI-001 */
static void test_hmi_row_of_offsets_too_wide_is_cut_at_16_characters(void)
{
    static const uint16_t widest[4] = { 1023u, 1023u, 1023u, 1023u };

    TEST_ASSERT_EQUAL_STRING("Z 1023>1023 1023", row_cal(DET_STATE_NORMAL, false, ZEROCAL_DECISION, 0u, widest));
}

/* @verifies REQ-CAL-002 REQ-HMI-011 */
static void test_hmi_row_hides_the_calibration_outside_normal_and_during_the_test(void)
{
    static const uint16_t zeros[4] = { 111u, 108u, 35u, 33u };

    /* A stuck-only FAULT does not cancel the calibration, but FAULT is what the operator reads. */
    TEST_ASSERT_EQUAL_STRING("FAULT", row_cal(DET_STATE_FAULT, false, ZEROCAL_RUNNING, 40u, zeros));
    TEST_ASSERT_EQUAL_STRING("FAULT", row_cal(DET_STATE_FAULT, false, ZEROCAL_DECISION, 0u, zeros));
    TEST_ASSERT_EQUAL_STRING("ALARM 1", row_cal(DET_STATE_ALARM_1, false, ZEROCAL_RUNNING, 40u, zeros));
    TEST_ASSERT_EQUAL_STRING("MAINT", row_cal(DET_STATE_MAINTENANCE, false, ZEROCAL_DECISION, 0u, zeros));
    TEST_ASSERT_EQUAL_STRING("TEST", row_cal(DET_STATE_NORMAL, true, ZEROCAL_RUNNING, 40u, zeros));
    TEST_ASSERT_EQUAL_STRING("TEST", row_cal(DET_STATE_NORMAL, true, ZEROCAL_DECISION, 0u, zeros));
    /* No calibration: RECAL again. */
    TEST_ASSERT_EQUAL_STRING("NORMAL RECAL", row_cal(DET_STATE_NORMAL, false, ZEROCAL_IDLE, 0u, zeros));
}

/* --- Calibration gesture: button and touch held together (REQ-CAL-001) --- */

static hmi_combo_t s_combo;

/** @brief One step of the gesture tracker; returns whether it reports the gesture. */
static bool combo_at(bool button, bool touch, uint32_t now_ms, bool *locked)
{
    bool gesture = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_step(&s_combo, button, touch, now_ms, &gesture, locked));
    return gesture;
}

/** @brief Hold both inputs every 100 ms from from_ms to to_ms included; returns the gestures reported. */
static uint8_t combo_hold(uint32_t from_ms, uint32_t to_ms)
{
    uint8_t gestures = 0u;
    uint32_t t = from_ms;
    bool locked = false;

    while ((to_ms - t) < 0x80000000u) {
        if (combo_at(true, true, t, &locked)) {
            gestures++;
        }
        TEST_ASSERT_TRUE(locked);
        t += 100u;
    }
    return gestures;
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_both_held_5_s_report_the_gesture_once_not_before(void)
{
    bool locked = false;

    TEST_ASSERT_EQUAL_UINT32(5000u, HMI_CAL_GESTURE_MS);
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_EQUAL_UINT8(0u, combo_hold(1000u, 5999u));      /* 4.999 s. */
    TEST_ASSERT_TRUE(combo_at(true, true, 6000u, &locked));     /* 5 s. */
    TEST_ASSERT_TRUE(locked);
    TEST_ASSERT_EQUAL_UINT8(0u, combo_hold(6100u, 30000u));     /* Held on: once only. */
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_one_input_alone_is_never_the_gesture_nor_locked(void)
{
    uint32_t t;
    bool locked = true;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    for (t = 0u; t < 20000u; t += 100u) {
        TEST_ASSERT_FALSE(combo_at(true, false, t, &locked));
        TEST_ASSERT_FALSE(locked);
    }
    for (t = 20000u; t < 40000u; t += 100u) {
        TEST_ASSERT_FALSE(combo_at(false, true, t, &locked));
        TEST_ASSERT_FALSE(locked);
    }
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_stays_locked_until_both_inputs_are_released(void)
{
    bool locked = false;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    (void)combo_hold(0u, 2000u);
    /* Touch released, button still held: the button long press must not act. */
    TEST_ASSERT_FALSE(combo_at(true, false, 2100u, &locked));
    TEST_ASSERT_TRUE(locked);
    TEST_ASSERT_FALSE(combo_at(true, false, 9000u, &locked));
    TEST_ASSERT_TRUE(locked);
    TEST_ASSERT_FALSE(combo_at(false, false, 9100u, &locked));
    TEST_ASSERT_FALSE(locked);
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_release_of_one_input_ends_the_hold_and_its_new_press_is_late(void)
{
    bool locked = false;
    uint32_t t;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_EQUAL_UINT8(0u, combo_hold(0u, 4900u));
    TEST_ASSERT_FALSE(combo_at(true, false, 5000u, &locked));   /* Touch lifted for one step. */
    /* Touch pressed again 5.1 s after the button: not a pair any more, and the lock stays. */
    for (t = 5100u; t < 20000u; t += 100u) {
        TEST_ASSERT_FALSE(combo_at(true, true, t, &locked));
        TEST_ASSERT_TRUE(locked);
    }
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_presses_999_ms_apart_pair_and_1000_ms_apart_do_not(void)
{
    bool locked = false;
    uint32_t t;

    TEST_ASSERT_EQUAL_UINT32(1000u, HMI_CAL_PAIR_MS);
    /* Button at 0, touch at 999 ms: a pair, the 5 s count from the touch. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_FALSE(combo_at(true, false, 0u, &locked));
    TEST_ASSERT_FALSE(locked);
    TEST_ASSERT_FALSE(combo_at(true, true, 999u, &locked));
    TEST_ASSERT_TRUE(locked);
    TEST_ASSERT_FALSE(combo_at(true, true, 5998u, &locked));
    TEST_ASSERT_TRUE(combo_at(true, true, 5999u, &locked));
    /* Touch first at 0, button at 500 ms: a pair too, whichever comes first. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_FALSE(combo_at(false, true, 0u, &locked));
    TEST_ASSERT_FALSE(combo_at(true, true, 500u, &locked));
    TEST_ASSERT_TRUE(locked);
    TEST_ASSERT_TRUE(combo_at(true, true, 5500u, &locked));
    /* Touch first at 0, button at 1000 ms: no pair, no lock, no gesture. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_FALSE(combo_at(false, true, 0u, &locked));
    for (t = 1000u; t < 20000u; t += 100u) {
        TEST_ASSERT_FALSE(combo_at(true, true, t, &locked));
        TEST_ASSERT_FALSE(locked);
    }
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_input_stuck_held_leaves_the_other_one_free(void)
{
    bool locked = true;
    uint32_t t;

    /* Button stuck pressed: touches of 6 s are neither the gesture nor locked. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    for (t = 0u; t < 60000u; t += 100u) {
        bool touch = (t >= 10000u) && (t < 16000u);

        TEST_ASSERT_FALSE(combo_at(true, touch, t, &locked));
        TEST_ASSERT_FALSE(locked);
    }
    /* Touch stuck active: the same for the button. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    for (t = 0u; t < 60000u; t += 100u) {
        bool button = (t >= 10000u) && (t < 16000u);

        TEST_ASSERT_FALSE(combo_at(button, true, t, &locked));
        TEST_ASSERT_FALSE(locked);
    }
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_new_hold_after_a_release_reports_again(void)
{
    bool locked = true;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_EQUAL_UINT8(1u, combo_hold(0u, 6000u));
    TEST_ASSERT_FALSE(combo_at(false, false, 6100u, &locked));
    TEST_ASSERT_FALSE(locked);
    TEST_ASSERT_EQUAL_UINT8(1u, combo_hold(6200u, 11200u));
}

/* @verifies REQ-CAL-001 */
static void test_hmi_combo_gesture_holds_across_the_clock_wrap(void)
{
    uint32_t start = 0xFFFFF000u;   /* 4.096 s before the wrap. */
    uint32_t t = start;

    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    t += 4900u;   /* Past the wrap. */
    TEST_ASSERT_EQUAL_UINT8(0u, combo_hold(start, t));
    t += 100u;
    TEST_ASSERT_EQUAL_UINT8(1u, combo_hold(t, t));
}

/* @verifies REQ-CAL-001 REQ-NFR-002 */
static void test_hmi_combo_rejects_null(void)
{
    bool gesture = false;
    bool locked = false;

    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_combo_init(NULL));
    TEST_ASSERT_EQUAL_INT(GG_OK, hmi_combo_init(&s_combo));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_combo_step(NULL, true, true, 0u, &gesture, &locked));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_combo_step(&s_combo, true, true, 0u, NULL, &locked));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hmi_combo_step(&s_combo, true, true, 0u, &gesture, NULL));
}

// DEV-03: Unity runner entry point, called by the test harness; MISRA 8.6 does not apply.
// cppcheck-suppress misra-c2012-8.6
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_hmi_press_shorter_than_one_second_is_a_short_press);
    RUN_TEST(test_hmi_press_between_one_and_three_seconds_is_neither);
    RUN_TEST(test_hmi_press_held_for_three_seconds_is_a_long_press_fired_once);
    RUN_TEST(test_hmi_press_rejects_null);
    RUN_TEST(test_hmi_ack_silences_alarm_1_buzzer_until_the_state_changes);
    RUN_TEST(test_hmi_alarm_2_silence_expires_after_60_seconds);
    RUN_TEST(test_hmi_silence_granted_in_alarm_1_does_not_carry_into_alarm_2);
    RUN_TEST(test_hmi_ack_outside_an_alarm_does_nothing);
    RUN_TEST(test_hmi_alarm_1_pattern_is_1_hz);
    RUN_TEST(test_hmi_alarm_2_pattern_is_4_hz);
    RUN_TEST(test_hmi_fault_beeps_once_every_five_seconds_and_cannot_be_silenced);
    RUN_TEST(test_hmi_quiet_states_keep_the_buzzer_off);
    RUN_TEST(test_hmi_functional_test_runs_buzzer_colours_and_relay_then_ends);
    RUN_TEST(test_hmi_null_arguments_are_rejected);
    RUN_TEST(test_hmi_format_lel_puts_the_tenth_after_the_point);
    RUN_TEST(test_hmi_format_lel_shows_negative_values_as_zero);
    RUN_TEST(test_hmi_format_lel_rejects_small_buffer_and_null);
    RUN_TEST(test_hmi_short_press_ends_at_999_ms);
    RUN_TEST(test_hmi_release_without_a_press_is_no_event);
    RUN_TEST(test_hmi_short_press_across_the_clock_wrap_is_still_short);
    RUN_TEST(test_hmi_ack_in_warmup_or_maintenance_silences_nothing_later);
    RUN_TEST(test_hmi_alarm_1_beep_lasts_exactly_half_a_second);
    RUN_TEST(test_hmi_alarm_2_beep_lasts_exactly_125_ms);
    RUN_TEST(test_hmi_fault_beep_lasts_exactly_200_ms);
    RUN_TEST(test_hmi_patterns_keep_their_rhythm_across_the_clock_wrap);
    RUN_TEST(test_hmi_functional_test_runs_until_its_last_millisecond);
    RUN_TEST(test_hmi_functional_test_releases_the_relay_for_exactly_one_step);
    RUN_TEST(test_hmi_format_lel_small_values_and_whole_numbers);
    RUN_TEST(test_hmi_second_press_in_alarm_2_does_not_extend_the_silence);
    RUN_TEST(test_hmi_press_after_the_60_s_of_alarm_2_has_no_effect);
    RUN_TEST(test_hmi_pressing_every_ten_seconds_cannot_keep_alarm_2_quiet);
    RUN_TEST(test_hmi_last_press_before_the_end_of_the_60_s_adds_nothing);
    RUN_TEST(test_hmi_new_alarm_2_episode_gets_its_own_60_s);
    RUN_TEST(test_hmi_alarm_1_silence_after_an_alarm_1_press_is_not_limited);
    RUN_TEST(test_hmi_alarm_2_silence_budget_across_the_clock_wrap);
    RUN_TEST(test_hmi_alarm_1_silence_does_not_use_up_the_alarm_2_budget);
    RUN_TEST(test_hmi_functional_test_shows_red_green_blue_yellow_then_off);
    RUN_TEST(test_hmi_long_press_is_timed_from_its_own_start);
    RUN_TEST(test_hmi_format_lel_writes_nothing_after_its_terminator);
    RUN_TEST(test_hmi_unknown_state_sounds_the_buzzer_continuously);
    RUN_TEST(test_hmi_row_shows_each_state);
    RUN_TEST(test_hmi_row_shows_recal_next_to_normal);
    RUN_TEST(test_hmi_row_hides_recal_in_the_alarms_and_in_fault);
    RUN_TEST(test_hmi_row_shows_recal_only_next_to_normal);
    RUN_TEST(test_hmi_row_shows_the_test_and_the_warm_up_extension);
    RUN_TEST(test_hmi_row_of_an_unknown_state_reads_fault);
    RUN_TEST(test_hmi_row_rejects_null_and_a_short_buffer);
    RUN_TEST(test_hmi_row_shows_cal_and_the_hours_left_next_to_normal);
    RUN_TEST(test_hmi_row_shows_the_old_and_new_offsets_during_the_decision);
    RUN_TEST(test_hmi_row_of_offsets_too_wide_is_cut_at_16_characters);
    RUN_TEST(test_hmi_row_hides_the_calibration_outside_normal_and_during_the_test);
    RUN_TEST(test_hmi_combo_both_held_5_s_report_the_gesture_once_not_before);
    RUN_TEST(test_hmi_combo_one_input_alone_is_never_the_gesture_nor_locked);
    RUN_TEST(test_hmi_combo_stays_locked_until_both_inputs_are_released);
    RUN_TEST(test_hmi_combo_release_of_one_input_ends_the_hold_and_its_new_press_is_late);
    RUN_TEST(test_hmi_combo_presses_999_ms_apart_pair_and_1000_ms_apart_do_not);
    RUN_TEST(test_hmi_combo_input_stuck_held_leaves_the_other_one_free);
    RUN_TEST(test_hmi_combo_new_hold_after_a_release_reports_again);
    RUN_TEST(test_hmi_combo_gesture_holds_across_the_clock_wrap);
    RUN_TEST(test_hmi_combo_rejects_null);
    return UNITY_END();
}
