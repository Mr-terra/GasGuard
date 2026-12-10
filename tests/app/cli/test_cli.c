/* Unit tests for app/cli: the `log` command dumps the event log over UART, a line per poll (REQ-LOG-004). */
#include "unity.h"
#include "common/gg_types/gg_types.h"
#include "app/cli/cli.h"
#include "hal/eeprom/eeprom_fake.h"
#include "services/eventlog/eventlog.h"

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/* DEV-03: Unity hooks, called by the framework; MISRA 8.6 and unusedFunction do not apply. */
// cppcheck-suppress misra-c2012-8.6
void setUp(void);
// cppcheck-suppress misra-c2012-8.6
void tearDown(void);

#define CAPTURE_MAX 512u
#define POLL_LIMIT 200u

/** @brief Text written by the CLI during one test. */
static char capture[CAPTURE_MAX];
static uint16_t capture_len;
/** @brief Number of next writes that fail, as when the transmit buffer is full. */
static uint8_t refuse_next;
static cli_t cli;

static gg_status_t capture_write(const uint8_t *data, uint8_t len)
{
    gg_status_t status = GG_OK;

    if (refuse_next > 0u) {
        refuse_next--;
        status = GG_ERR_TIMEOUT;
    } else {
        uint8_t i;

        for (i = 0u; (i < len) && (capture_len < (CAPTURE_MAX - 1u)); i++) {
            capture[capture_len] = (char)data[i];
            capture_len++;
        }
        capture[capture_len] = '\0';
    }
    return status;
}

void setUp(void)
{
    hal_eeprom_fake_reset();
    capture_len = 0u;
    capture[0] = '\0';
    refuse_next = 0u;
    TEST_ASSERT_EQUAL_INT(GG_OK, cli_init(&cli));
}

void tearDown(void) {}

/** @brief Feed a whole command line, ending with a newline. */
static gg_status_t type_line(const char *text)
{
    gg_status_t status = GG_OK;
    uint8_t i;

    for (i = 0u; (status == GG_OK) && (text[i] != '\0'); i++) {
        status = cli_feed(&cli, (uint8_t)text[i], capture_write);
    }
    if (status == GG_OK) {
        status = cli_feed(&cli, (uint8_t)'\n', capture_write);
    }
    return status;
}

/** @brief Poll until the dump is over, as the main loop does every 10 ms. */
static void drain(void)
{
    uint16_t n;

    for (n = 0u; (n < POLL_LIMIT) && cli.dumping; n++) {
        (void)cli_poll(&cli, capture_write);
    }
    TEST_ASSERT_FALSE(cli.dumping);
}

/** @brief Append one event with the event log, as the firmware does. */
static void log_event(uint32_t uptime_s, eventlog_code_t code, uint16_t arg)
{
    eventlog_entry_t entry;

    entry.uptime_s = uptime_s;
    entry.code = code;
    entry.arg = arg;
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_append(&entry));
}

/* @verifies REQ-LOG-004 */
static void test_cli_log_on_an_empty_log_prints_only_the_end_line(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("END\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_log_prints_each_written_slot_with_its_code_name(void)
{
    log_event(10u, EVENTLOG_MODE_CHANGE, 1u);
    log_event(20u, EVENTLOG_FAULT, 2u);
    log_event(30u, EVENTLOG_OVERRUN, 3u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 10 MODE 1\r\n1 20 FAULT 2\r\n2 30 OVERRUN 3\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_log_skips_slots_that_hold_no_valid_entry(void)
{
    log_event(5u, EVENTLOG_RESET, 1u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 5 RESET 1\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_prints_large_uptimes_in_full(void)
{
    log_event(4294967295u, EVENTLOG_CONFIG, 0u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 4294967295 CONFIG 0\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_dump_resumes_when_the_transmit_buffer_is_full(void)
{
    log_event(10u, EVENTLOG_MODE_CHANGE, 1u);
    log_event(20u, EVENTLOG_FAULT, 2u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    refuse_next = 5u;
    drain();
    TEST_ASSERT_EQUAL_STRING("0 10 MODE 1\r\n1 20 FAULT 2\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_unknown_or_too_long_command_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("help"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    capture_len = 0u;
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("logxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_empty_line_prints_nothing(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line(""));
    TEST_ASSERT_EQUAL_UINT16(0u, capture_len);
    TEST_ASSERT_FALSE(cli.dumping);
}

/* @verifies REQ-LOG-004 */
static void test_cli_write_error_on_an_answer_is_returned(void)
{
    refuse_next = 1u;
    TEST_ASSERT_EQUAL_INT(GG_ERR_TIMEOUT, type_line("status"));
}

/* @verifies REQ-NFR-002 */
static void test_cli_rejects_null_arguments(void)
{
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_init(NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_feed(NULL, 'l', capture_write));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_feed(&cli, 'l', NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_poll(NULL, capture_write));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_poll(&cli, NULL));
}

/* @verifies REQ-LOG-004 */
static void test_cli_names_the_channel_and_display_codes(void)
{
    log_event(1u, EVENTLOG_CHANNEL_FAULT, 0u);
    log_event(2u, EVENTLOG_DISPLAY_FAULT, 0u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 1 CHANNEL 0\r\n1 2 DISPLAY 0\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_names_the_bandgap_code(void)
{
    log_event(61u, EVENTLOG_BANDGAP, 251u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 61 BANDGAP 251\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_prints_a_maintenance_peak_as_channel_and_value(void)
{
    log_event(700u, EVENTLOG_MAINT_PEAK, (uint16_t)(((uint16_t)1u << EVENTLOG_PEAK_CHANNEL_SHIFT) | 516u));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 700 PEAK 1 516\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 REQ-FUN-007 */
static void test_cli_prints_a_zero_low_as_channel_and_lowest_value(void)
{
    log_event(3720u, EVENTLOG_ZERO_LOW, (uint16_t)(((uint16_t)1u << EVENTLOG_PEAK_CHANNEL_SHIFT) | 29u));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 3720 ZERO_LOW 1 29\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 REQ-CAL-003 */
static void test_cli_prints_a_calibration_step_and_its_detail(void)
{
    uint32_t arg = EVENTLOG_CAL_CANCELLED;

    arg <<= EVENTLOG_CAL_STEP_SHIFT;
    arg |= EVENTLOG_CAL_BY_CHANNEL;
    arg += 1u;   /* The MQ-2: detail 9. */
    log_event(7200u, EVENTLOG_CAL, (uint16_t)arg);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 7200 CAL 2 9\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 REQ-CAL-004 REQ-CAL-005 */
static void test_cli_prints_a_calibration_offset_as_channel_and_value(void)
{
    log_event(259320u, EVENTLOG_CAL_ZERO, (uint16_t)(((uint16_t)1u << EVENTLOG_PEAK_CHANNEL_SHIFT) | 33u));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("0 259320 CAL_ZERO 1 33\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_status_prints_the_last_snapshot(void)
{
    cli_status_t snap = { 1u, 64, 135u, 30u, 512u, true };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_status(&cli, &snap));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status"));
    TEST_ASSERT_EQUAL_STRING("STATUS 1 64 135 30 512 1\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_status_before_any_snapshot_prints_zeros(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status"));
    TEST_ASSERT_EQUAL_STRING("STATUS 0 0 0 0 0 0\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_status_prints_a_negative_concentration_as_zero(void)
{
    cli_status_t snap = { 1u, -5, 100u, 100u, 0u, false };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_status(&cli, &snap));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status"));
    TEST_ASSERT_EQUAL_STRING("STATUS 1 0 100 100 0 0\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_status_with_extra_text_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("statu"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    capture_len = 0u;
    capture[0] = '\0';
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status2"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_set_status(NULL, NULL));
}

/** @brief Forget what the CLI printed so far. */
static void clear_capture(void)
{
    capture_len = 0u;
    capture[0] = '\0';
}

/* @verifies REQ-LOG-004 */
static void test_cli_log_with_a_carriage_return_is_accepted(void)
{
    /* Terminals send CR LF: the CR must not make "log" an unknown command. */
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log\r"));
    drain();
    TEST_ASSERT_EQUAL_STRING("END\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_command_after_a_refused_line_works(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("logxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    clear_capture();
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    drain();
    TEST_ASSERT_EQUAL_STRING("END\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_command_that_starts_like_log_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("lo"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    clear_capture();
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("logs"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    TEST_ASSERT_FALSE(cli.dumping);
}

/* @verifies REQ-LOG-004 */
static void test_cli_line_of_the_maximum_length_is_refused_and_does_not_overflow(void)
{
    char line[CLI_LINE_MAX + 1u];
    uint8_t i;

    for (i = 0u; i < CLI_LINE_MAX; i++) {
        line[i] = 'x';
    }
    line[CLI_LINE_MAX] = '\0';
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line(line));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_full_log_dumps_all_110_entries_then_the_end_line(void)
{
    uint8_t i;
    uint16_t lines = 0u;
    uint16_t c;

    for (i = 0u; i < EVENTLOG_ENTRIES; i++) {
        log_event((uint32_t)i, EVENTLOG_FAULT, 0u);
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    /* The capture holds 512 bytes: count the lines as they come, poll by poll. */
    for (c = 0u; (c < 1000u) && cli.dumping; c++) {
        clear_capture();
        (void)cli_poll(&cli, capture_write);
        if (capture_len > 0u) {
            lines++;
        }
    }
    TEST_ASSERT_FALSE(cli.dumping);
    TEST_ASSERT_EQUAL_UINT16(EVENTLOG_ENTRIES + 1u, lines);   /* 110 entries and END. */
    TEST_ASSERT_EQUAL_STRING("END\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_status_prints_the_largest_values_in_full(void)
{
    cli_status_t snap = { 5u, INT16_MAX, 1023u, 1023u, 1023u, true };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_status(&cli, &snap));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status"));
    TEST_ASSERT_EQUAL_STRING("STATUS 5 32767 1023 1023 1023 1\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_status_shows_the_latest_snapshot_not_an_older_one(void)
{
    cli_status_t first = { 1u, 10, 120u, 40u, 430u, true };
    cli_status_t second = { 2u, 150, 260u, 40u, 430u, true };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_status(&cli, &first));
    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_status(&cli, &second));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status"));
    TEST_ASSERT_EQUAL_STRING("STATUS 2 150 260 40 430 1\r\n", capture);
}

/* @verifies REQ-LOG-005 */
static void test_cli_set_status_rejects_null(void)
{
    cli_status_t snap = { 1u, 0, 0u, 0u, 0u, false };

    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_set_status(NULL, &snap));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_set_status(&cli, NULL));
}

/* @verifies REQ-LOG-006 */
static void test_cli_cfg_prints_the_configuration_in_use(void)
{
    cli_config_t config = { .al1 = 100, .al2 = 250, .hysteresis = 20, .warmup_s = 120u, .zero_mq5 = 111u, .zero_mq2 = 35u, .source = 2u };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &config));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 100 250 20 120 111 35 2\r\n", capture);
}

/* @verifies REQ-LOG-006 */
static void test_cli_cfg_before_any_configuration_prints_zeros(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 0 0 0 0 0 0 0\r\n", capture);
}

/* @verifies REQ-LOG-006 REQ-NFR-002 */
static void test_cli_cfg_with_extra_text_is_refused_and_null_is_rejected(void)
{
    cli_config_t config = { .al1 = 100, .al2 = 250, .hysteresis = 20, .warmup_s = 120u, .zero_mq5 = 111u, .zero_mq2 = 35u, .source = 2u };

    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cf"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    clear_capture();
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg set"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_set_config(NULL, &config));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, cli_set_config(&cli, NULL));
}

/* @verifies REQ-LOG-006 REQ-LOG-005 */
static void test_cli_cfg_and_status_each_print_their_own_line(void)
{
    /* A near miss: `status` never answers with the configuration, nor `cfg` with the state. */
    cli_config_t config = { .al1 = 150, .al2 = 300, .hysteresis = 30, .warmup_s = 60u, .zero_mq5 = 120u, .zero_mq2 = 40u, .source = 0u };
    cli_status_t snap = { 1u, 64, 135u, 30u, 512u, true };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &config));
    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_status(&cli, &snap));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("status"));
    TEST_ASSERT_EQUAL_STRING("STATUS 1 64 135 30 512 1\r\n", capture);
    clear_capture();
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 150 300 30 60 120 40 0\r\n", capture);
}

/* @verifies REQ-LOG-006 */
static void test_cli_cfg_prints_the_widest_values_in_full_and_a_negative_one_as_zero(void)
{
    /* Limits: the largest valid settings (AL2 60 %LEL, warm-up 600 s, zeros at their
     * ceilings 160 and 80), and a value below zero, which validation never lets
     * through, printed as 0 like `status`. */
    cli_config_t widest = { .al1 = 599, .al2 = 600, .hysteresis = 598, .warmup_s = 600u, .zero_mq5 = 160u, .zero_mq2 = 80u, .source = 1u };
    cli_config_t negative = { .al1 = -1, .al2 = 250, .hysteresis = 20, .warmup_s = 120u, .zero_mq5 = 111u, .zero_mq2 = 35u, .source = 2u };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &widest));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 599 600 598 600 160 80 1\r\n", capture);
    clear_capture();
    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &negative));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 0 250 20 120 111 35 2\r\n", capture);
}

/* @verifies REQ-LOG-006 */
static void test_cli_cfg_prints_the_two_zero_offsets_in_channel_order(void)
{
    /* MQ-5 first, then MQ-2: two different values, so a swap is seen; zero itself is printed. */
    cli_config_t config = { .al1 = 100, .al2 = 250, .hysteresis = 20, .warmup_s = 120u, .zero_mq5 = 0u, .zero_mq2 = 79u, .source = 0u };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &config));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 100 250 20 120 0 79 0\r\n", capture);
}

/* @verifies REQ-LOG-006 */
static void test_cli_cfg_longest_line_is_printed_whole_with_its_line_end(void)
{
    /* Limit: every field at the largest value its type holds, never a valid
     * configuration, still fits the output buffer with its line end. */
    cli_config_t config = { .al1 = INT16_MAX, .al2 = INT16_MAX, .hysteresis = INT16_MAX, .warmup_s = UINT16_MAX, .zero_mq5 = UINT16_MAX, .zero_mq2 = UINT16_MAX, .source = UINT8_MAX };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &config));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 32767 32767 32767 65535 65535 65535 255\r\n", capture);
}

/* @verifies REQ-LOG-006 */
static void test_cli_cfg_answer_is_sent_again_when_the_transmit_buffer_was_full(void)
{
    /* False negative: a refused write must not lose the answer for good. */
    cli_config_t config = { .al1 = 100, .al2 = 250, .hysteresis = 20, .warmup_s = 120u, .zero_mq5 = 111u, .zero_mq2 = 35u, .source = 2u };

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_set_config(&cli, &config));
    refuse_next = 1u;
    TEST_ASSERT_EQUAL_INT(GG_ERR_TIMEOUT, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("", capture);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("CFG 100 250 20 120 111 35 2\r\n", capture);
}

/* @verifies REQ-LOG-004 */
static void test_cli_poll_reports_ok_when_idle_and_over_unwritten_slots(void)
{
    /* One entry in a ring of 110: the dump skips 109 unwritten slots, and every
     * step of it, like a poll with no dump, reports GG_OK. */
    uint16_t n;
    gg_status_t status = GG_OK;

    TEST_ASSERT_EQUAL_INT(GG_OK, cli_poll(&cli, capture_write));
    log_event(10u, EVENTLOG_MODE_CHANGE, 1u);
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    for (n = 0u; (n < POLL_LIMIT) && cli.dumping && (status == GG_OK); n++) {
        status = cli_poll(&cli, capture_write);
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, status);
    TEST_ASSERT_FALSE(cli.dumping);
    TEST_ASSERT_EQUAL_STRING("0 10 MODE 1\r\nEND\r\n", capture);
}

/* @verifies REQ-LOG-004 REQ-LOG-006 */
static void test_cli_bytes_past_the_line_limit_never_run_a_command(void)
{
    /* A full line of noise, then a stray 0xFF and a command on the same line: the
     * bytes past CLI_LINE_MAX are dropped, so the whole line is refused. */
    uint8_t i;

    for (i = 0u; i < CLI_LINE_MAX; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, cli_feed(&cli, (uint8_t)'x', capture_write));
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, cli_feed(&cli, 0xFFu, capture_write));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("log"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
    TEST_ASSERT_FALSE(cli.dumping);

    /* The same with `cfg`: refused, the configuration is not printed. */
    clear_capture();
    for (i = 0u; i < CLI_LINE_MAX; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, cli_feed(&cli, (uint8_t)'x', capture_write));
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, cli_feed(&cli, 0xFFu, capture_write));
    TEST_ASSERT_EQUAL_INT(GG_OK, type_line("cfg"));
    TEST_ASSERT_EQUAL_STRING("ERR\r\n", capture);
}

// DEV-03: Unity runner entry point, called by the test harness; MISRA 8.6 does not apply.
// cppcheck-suppress misra-c2012-8.6
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cli_log_on_an_empty_log_prints_only_the_end_line);
    RUN_TEST(test_cli_log_prints_each_written_slot_with_its_code_name);
    RUN_TEST(test_cli_log_skips_slots_that_hold_no_valid_entry);
    RUN_TEST(test_cli_prints_large_uptimes_in_full);
    RUN_TEST(test_cli_names_the_channel_and_display_codes);
    RUN_TEST(test_cli_names_the_bandgap_code);
    RUN_TEST(test_cli_prints_a_maintenance_peak_as_channel_and_value);
    RUN_TEST(test_cli_prints_a_zero_low_as_channel_and_lowest_value);
    RUN_TEST(test_cli_prints_a_calibration_step_and_its_detail);
    RUN_TEST(test_cli_prints_a_calibration_offset_as_channel_and_value);
    RUN_TEST(test_cli_status_prints_the_last_snapshot);
    RUN_TEST(test_cli_status_before_any_snapshot_prints_zeros);
    RUN_TEST(test_cli_status_prints_a_negative_concentration_as_zero);
    RUN_TEST(test_cli_status_with_extra_text_is_refused);
    RUN_TEST(test_cli_dump_resumes_when_the_transmit_buffer_is_full);
    RUN_TEST(test_cli_unknown_or_too_long_command_is_refused);
    RUN_TEST(test_cli_empty_line_prints_nothing);
    RUN_TEST(test_cli_write_error_on_an_answer_is_returned);
    RUN_TEST(test_cli_rejects_null_arguments);
    RUN_TEST(test_cli_log_with_a_carriage_return_is_accepted);
    RUN_TEST(test_cli_command_after_a_refused_line_works);
    RUN_TEST(test_cli_command_that_starts_like_log_is_refused);
    RUN_TEST(test_cli_line_of_the_maximum_length_is_refused_and_does_not_overflow);
    RUN_TEST(test_cli_full_log_dumps_all_110_entries_then_the_end_line);
    RUN_TEST(test_cli_status_prints_the_largest_values_in_full);
    RUN_TEST(test_cli_status_shows_the_latest_snapshot_not_an_older_one);
    RUN_TEST(test_cli_set_status_rejects_null);
    RUN_TEST(test_cli_cfg_prints_the_configuration_in_use);
    RUN_TEST(test_cli_cfg_before_any_configuration_prints_zeros);
    RUN_TEST(test_cli_cfg_with_extra_text_is_refused_and_null_is_rejected);
    RUN_TEST(test_cli_cfg_and_status_each_print_their_own_line);
    RUN_TEST(test_cli_cfg_prints_the_widest_values_in_full_and_a_negative_one_as_zero);
    RUN_TEST(test_cli_cfg_prints_the_two_zero_offsets_in_channel_order);
    RUN_TEST(test_cli_cfg_longest_line_is_printed_whole_with_its_line_end);
    RUN_TEST(test_cli_cfg_answer_is_sent_again_when_the_transmit_buffer_was_full);
    RUN_TEST(test_cli_poll_reports_ok_when_idle_and_over_unwritten_slots);
    RUN_TEST(test_cli_bytes_past_the_line_limit_never_run_a_command);
    return UNITY_END();
}
