/* Integration tests of the firmware application layer on the host fakes (SC-11 .. SC-16 build on these). */
#include "unity.h"
#include "common/gg_types/gg_types.h"
#include "app/firmware/firmware.h"
#include "hal/adc/adc.h"
#include "hal/adc/adc_fake.h"
#include "hal/eeprom/eeprom.h"
#include "hal/eeprom/eeprom_fake.h"
#include "hal/gpio/gpio.h"
#include "hal/gpio/gpio_fake.h"
#include "hal/stack/stack.h"
#include "hal/stack/stack_fake.h"
#include "services/config/config.h"
#include "services/eventlog/eventlog.h"
#include "services/zerocal/zerocal.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* DEV-03: Unity hooks, called by the framework; MISRA 8.6 and unusedFunction do not apply. */
// cppcheck-suppress misra-c2012-8.6
void setUp(void);
// cppcheck-suppress misra-c2012-8.6
void tearDown(void);

/**
 * @brief Raw value of clean air on both channels, for the raw-only diagnostics.
 *
 * Above the open-circuit limit; below both zero offsets, so it reads 0 %LEL
 * (2 %LEL on the simulation MQ-5, which has no offset).
 */
#define CLEAN_RAW 20u
/** @brief Clean air plus 2 LSB: the MQ-2 jitter of the frozen-channel test. */
#define CLEAN_RAW_PLUS_2 22u
/** @brief Gas level between AL1 and AL2: 15 %LEL, in LSB above a channel's zero offset. */
#define ALARM_1_RAW 150u
/** @brief Gas level above AL2: 30 %LEL, in LSB above a channel's zero offset. */
#define ALARM_2_RAW 300u
/** @brief Raw value on the MQ-5 that reads 15 %LEL after its zero offset. */
#define MQ5_ALARM_1_RAW (ALARM_1_RAW + CONFIG_ZERO_MQ5_DEFAULT)
/** @brief Raw value on the MQ-5 that reads 30 %LEL after its zero offset. */
#define MQ5_ALARM_2_RAW (ALARM_2_RAW + CONFIG_ZERO_MQ5_DEFAULT)
/** @brief Raw value on the MQ-2 that reads 15 %LEL after its zero offset. */
#define MQ2_ALARM_1_RAW (ALARM_1_RAW + CONFIG_ZERO_MQ2_DEFAULT)
/** @brief Raw value on the MQ-2 that reads 30 %LEL after its zero offset. */
#define MQ2_ALARM_2_RAW (ALARM_2_RAW + CONFIG_ZERO_MQ2_DEFAULT)
/** @brief Small MQ-2 reading (1 %LEL after its zero offset), above the open-circuit limit. */
#define MQ2_LOW_RAW (CONFIG_ZERO_MQ2_DEFAULT + 10u)
/** @brief Hold time of a long press, in main loop steps. */
#define HOLD_LONG_TICKS 35u
/** @brief One step of the main loop, in milliseconds. */
#define TICK_MS 100u
/** @brief Step of a held touch on which the 3 s long press is taken (0 = first held step). */
#define TOUCH_ACCEPT_STEP 31u

static firmware_t fw;
static uint32_t now_test;

void setUp(void)
{
    hal_eeprom_fake_reset();
    hal_adc_fake_reset();
    hal_gpio_fake_reset();
    hal_stack_fake_reset();
    (void)hal_gpio_init();
}

void tearDown(void) {}

/** @brief Set both gas channels to the same raw value (clean air, rails, stuck tests). */
static void set_gas_raw(uint16_t raw)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, raw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, raw));
}

/**
 * @brief Lowest MQ-5 raw value that reads at least the given level, in 0.1 %LEL.
 *
 * With the gain of one (product build) it reads the level exactly. With the gain
 * of the simulation potentiometer (about 1.05) a level that falls between two raw
 * steps reads 0.1 %LEL more (never less): 51 levels out of 1000 do, AL2 (25.0)
 * among them, so the exact-limit tests at AL2 use the MQ-2 only.
 *
 * @param level  Gas level, in 0.1 %LEL.
 * @return The raw MQ-5 value.
 */
static uint16_t mq5_raw_for(uint16_t level)
{
    uint32_t steps = level;

    steps *= (uint32_t)CALIB_GAIN_ONE;
    steps += FIRMWARE_GAIN_Q8_MQ5;
    steps -= 1u;
    steps /= FIRMWARE_GAIN_Q8_MQ5;
    steps += CONFIG_ZERO_MQ5_DEFAULT;
    return (uint16_t)steps;
}

/**
 * @brief Level read on the MQ-5 for a raw value, as calib_to_lel() computes it.
 * @param raw  Raw MQ-5 value.
 * @return The level in 0.1 %LEL: 0 at or below the zero, saturated at INT16_MAX.
 */
static gg_conc_t mq5_level_of(uint16_t raw)
{
    uint32_t units = 0u;

    if (raw > CONFIG_ZERO_MQ5_DEFAULT) {
        units = raw;
        units -= CONFIG_ZERO_MQ5_DEFAULT;
        units *= FIRMWARE_GAIN_Q8_MQ5;
        units /= (uint32_t)CALIB_GAIN_ONE;
    }
    if (units > (uint32_t)INT16_MAX) {
        units = (uint32_t)INT16_MAX;
    }
    return (gg_conc_t)units;
}

/**
 * @brief Set the MQ-2 to a gas level and the MQ-5 to clean air.
 *
 * The MQ-2 has a gain of one in both builds, so the level is read exactly: used
 * by the tests at a limit that the simulation MQ-5 cannot read exactly (AL2).
 *
 * @param level  Gas level, in 0.1 %LEL above the MQ-2 zero offset.
 */
static void set_mq2_level_only(uint16_t level)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CLEAN_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, (uint16_t)(level + CONFIG_ZERO_MQ2_DEFAULT)));
}

/** @brief Set both gas channels to the same gas level, in 0.1 %LEL above each zero offset. */
static void set_gas_level(uint16_t level)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, mq5_raw_for(level)));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, (uint16_t)(level + CONFIG_ZERO_MQ2_DEFAULT)));
}

/** @brief Byte written over the whole firmware state before each boot. */
#define FW_GARBAGE 0xA5

/**
 * @brief Boot with no stored configuration, so the defaults are used.
 *
 * The firmware state is first filled with a garbage pattern: firmware_boot()
 * must set every field it reads later, whatever the memory held before.
 */
static void boot_defaults(void)
{
    now_test = 0u;
    (void)memset(&fw, FW_GARBAGE, sizeof(fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_stack_paint());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_boot(&fw, HAL_RESET_POWER_ON, 0u));
}

/**
 * @brief One pass of the main loop at 100 ms: sample, HMI inputs, outputs (as main.c does).
 *
 * The arguments say whether each input is pressed. The button module is active
 * high, so the raw pin level passed to firmware_inputs() is the same as pressed.
 */
static void fw_tick(bool button_pressed, bool touch_pressed)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, now_test));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_inputs(&fw, now_test, button_pressed, touch_pressed));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, now_test));
    now_test += TICK_MS;
}

/** @brief n passes of the loop with the same button and touch levels. */
static void fw_ticks(uint32_t n, bool button, bool touch)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        fw_tick(button, touch);
    }
}

/** @brief Number of valid log entries with this code; any argument when arg is ANY_ARG. */
#define ANY_ARG 0xFFFFu
static uint8_t count_entries(eventlog_code_t code, uint16_t arg)
{
    eventlog_entry_t entry;
    uint8_t slot;
    uint8_t count = 0u;

    for (slot = 0u; slot < EVENTLOG_ENTRIES; slot++) {
        if ((eventlog_read_slot(slot, &entry) == GG_OK) && (entry.code == code)
            && ((arg == ANY_ARG) || (entry.arg == arg))) {
            count++;
        }
    }
    return count;
}

/**
 * @brief Check that no log entry is stamped after the given time (REQ-LOG-002).
 *
 * The uptime is in seconds: an entry written at now_ms reads at most now_ms / 1000.
 */
static void assert_uptimes_not_after(uint32_t now_ms)
{
    eventlog_entry_t entry;
    uint8_t slot;

    for (slot = 0u; slot < EVENTLOG_ENTRIES; slot++) {
        if (eventlog_read_slot(slot, &entry) == GG_OK) {
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(now_ms / FIRMWARE_MS_PER_S, entry.uptime_s);
        }
    }
}

/** @brief Uptime of the first log entry with this code; UINT32_MAX when there is none. */
static uint32_t uptime_of(eventlog_code_t code)
{
    eventlog_entry_t entry;
    uint8_t slot;
    uint32_t uptime = UINT32_MAX;

    for (slot = 0u; (slot < EVENTLOG_ENTRIES) && (uptime == UINT32_MAX); slot++) {
        if ((eventlog_read_slot(slot, &entry) == GG_OK) && (entry.code == code)) {
            uptime = entry.uptime_s;
        }
    }
    return uptime;
}

/** @brief Fault code of the detector now. */
static detector_fault_code_t fault_code_now(void)
{
    detector_fault_code_t code = DET_FAULT_NONE;

    TEST_ASSERT_EQUAL_INT(GG_OK, detector_fault_code(&fw.det, &code));
    return code;
}

/** @brief Boot, then run past the 120 s warm-up on clean air: the detector is in NORMAL. */
static void boot_and_reach_normal(void)
{
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    fw_ticks(1210u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-SAF-006 */
static void test_firmware_boot_logs_the_reset_cause(void)
{
    eventlog_entry_t entry;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(0u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_RESET, entry.code);
    TEST_ASSERT_EQUAL_UINT16((uint16_t)HAL_RESET_POWER_ON, entry.arg);
}

/* @verifies REQ-CFG-002 */
static void test_firmware_boot_logs_when_defaults_are_used(void)
{
    eventlog_entry_t entry;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(1u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_CONFIG, entry.code);
    TEST_ASSERT_EQUAL_UINT16((uint16_t)CONFIG_SRC_DEFAULTS, entry.arg);
}

/* @verifies REQ-SAF-001 */
static void test_firmware_boot_starts_in_warmup_and_the_output_follows_it(void)
{
    bool energised = false;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_TRUE(energised);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, 0u));
    TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_RELAY));
}

/* @verifies REQ-ALM-001 REQ-ALM-007 */
static void test_firmware_alarm_1_after_warmup_and_three_samples(void)
{
    uint8_t i;
    eventlog_entry_t entry;

    boot_defaults();
    /* Above its zero, one raw LSB is 0.1 %LEL: both channels at 15 %LEL. The first
     * sample after the 120 s warm-up sees gas above AL1, so the warm-up is extended
     * by 60 s (REQ-ALM-007); ALARM_1 comes 3 samples after its end. */
    set_gas_level(ALARM_1_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    for (i = 0u; i < 3u; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 190000u + (uint32_t)i * 100u));
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_MODE_CHANGE, entry.code);
    TEST_ASSERT_EQUAL_UINT32(190u, entry.uptime_s);
}

/* @verifies REQ-FUN-006 */
static void test_firmware_mq5_channel_reads_the_mapped_adc_input(void)
{
    uint8_t other = 0u;

#ifdef GG_SIM_POT
    /* Simulation build: A2 is the MQ-5 channel, A0 is not used. */
    other = 0u;
#else
    /* Normal build: A0 is the MQ-5 channel, A2 is not used. */
    other = 2u;
#endif
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_1_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(other, ALARM_2_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(mq5_level_of(MQ5_ALARM_1_RAW), firmware_concentration(&fw));
}

/* @verifies REQ-FUN-003 REQ-FUN-005 */
static void test_firmware_each_channel_subtracts_its_own_zero(void)
{
    boot_defaults();
    /* MQ-5 20 raw above its zero reads 2 %LEL (2.1 with the simulation gain); the MQ-2
     * 10 raw above its own zero reads 1 %LEL. The maximum is the MQ-5. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT + 20u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, MQ2_LOW_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(mq5_level_of(CONFIG_ZERO_MQ5_DEFAULT + 20u), firmware_concentration(&fw));
    /* Lowest clean-air values seen by the ADC over 2.5 days on the bench (2026-11-15 to 17). */
    TEST_ASSERT_EQUAL_UINT16(35u, CONFIG_ZERO_MQ2_DEFAULT);
    TEST_ASSERT_EQUAL_UINT16(256u, FIRMWARE_GAIN_Q8_MQ2);
#ifndef GG_SIM_POT
    /* Product: one raw LSB is 0.1 %LEL on both channels, so 20 raw read 2.0 %LEL exactly. */
    TEST_ASSERT_EQUAL_UINT16(111u, CONFIG_ZERO_MQ5_DEFAULT);
    TEST_ASSERT_EQUAL_UINT16(256u, FIRMWARE_GAIN_Q8_MQ5);
    TEST_ASSERT_EQUAL_INT(20, firmware_concentration(&fw));
#else
    /* Simulation: the potentiometer end stops (36 and 986 raw) read 0 and 100 %LEL; 20 raw read 2.1 %LEL. */
    TEST_ASSERT_EQUAL_UINT16(36u, CONFIG_ZERO_MQ5_DEFAULT);
    TEST_ASSERT_EQUAL_UINT16(270u, FIRMWARE_GAIN_Q8_MQ5);
    TEST_ASSERT_EQUAL_INT(21, firmware_concentration(&fw));
#endif
}

/* @verifies REQ-FUN-003 REQ-CFG-001 */
static void test_firmware_uses_the_mq5_zero_stored_in_the_configuration(void)
{
    config_t cfg;

    /* A stored MQ-5 zero of 130: raw 150 is 20 raw above it, not 39 above the default. */
    TEST_ASSERT_EQUAL_INT(GG_OK, config_defaults(&cfg));
    cfg.zero_raw[CONFIG_CH_MQ5] = 130u;
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 150u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CONFIG_ZERO_MQ2_DEFAULT));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
#ifndef GG_SIM_POT
    TEST_ASSERT_EQUAL_INT(20, firmware_concentration(&fw));
#else
    TEST_ASSERT_EQUAL_INT(21, firmware_concentration(&fw));
#endif
}

/* @verifies REQ-FUN-003 REQ-CFG-001 */
static void test_firmware_uses_the_mq2_zero_stored_in_the_configuration(void)
{
    config_t cfg;

    /* A stored MQ-2 zero of 50: raw 80 reads 3.0 %LEL; with the default zero (35) it would read 4.5. */
    TEST_ASSERT_EQUAL_INT(GG_OK, config_defaults(&cfg));
    cfg.zero_raw[CONFIG_CH_MQ2] = 50u;
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, 80u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(30, firmware_concentration(&fw));
}

/* @verifies REQ-FUN-003 REQ-CFG-002 */
static void test_firmware_without_a_stored_configuration_uses_the_default_zeros(void)
{
    /* No valid copy: the default zeros are used, so each zero reads 0 %LEL on its channel. */
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CONFIG_ZERO_MQ2_DEFAULT));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(0, firmware_concentration(&fw));
}

/* @verifies REQ-FUN-003 */
static void test_firmware_mq5_below_its_zero_reads_zero(void)
{
    /* Both builds: the product MQ-5 zero (111) and the potentiometer zero (36, its left end stop). */
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, MQ2_LOW_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(10, firmware_concentration(&fw));
}

/* @verifies REQ-FUN-003 REQ-FUN-005 */
static void test_firmware_mq5_alone_above_al2_raises_alarm_2(void)
{
    bool energised = true;

    boot_and_reach_normal();
    /* MQ-2 stays clean: the alarm comes from the MQ-5 path, offset included. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_2_RAW));
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
}

/* @verifies REQ-HMI-001 */
static void test_firmware_concentration_is_the_last_sample_for_the_display(void)
{
    boot_defaults();
    /* Both channels 150 raw above their own zero offset: 15 %LEL, a little more on the
     * MQ-5 of the simulation build (gain above one), which is then the maximum. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_1_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, MQ2_ALARM_1_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u));
    TEST_ASSERT_EQUAL_INT(mq5_level_of(MQ5_ALARM_1_RAW), firmware_concentration(&fw));
}

/* @verifies REQ-SAF-007 */
static void test_firmware_both_channels_short_raise_fault_and_drop_the_relay(void)
{
    uint8_t i;
    bool energised = true;
    eventlog_entry_t entry;

    boot_defaults();
    set_gas_raw(1020u);
    for (i = 0u; i < 5u; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, 130000u + (uint32_t)i * 100u));
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
    TEST_ASSERT_FALSE(hal_gpio_fake_level(HAL_GPIO_PIN_RELAY));
    TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER));
    /* Out-of-range readings are never used: the fault comes at the first sample,
     * and the mode change to FAULT (slot 2) is followed by the fault (slot 3). */
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_MODE_CHANGE, entry.code);
    TEST_ASSERT_EQUAL_UINT16((uint16_t)DET_STATE_FAULT, entry.arg);
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(3u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_FAULT, entry.code);
}

/* @verifies REQ-HMI-008 */
static void test_firmware_touch_for_three_seconds_enters_maintenance(void)
{
    bool energised = false;

    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    /* REQ-HMI-009: an alarm is shown but not output; the relay keeps its healthy state. */
    set_gas_level(ALARM_2_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_TRUE(energised);
    TEST_ASSERT_FALSE(hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER));
}

/* @verifies REQ-HMI-008 */
static void test_firmware_touch_shorter_than_three_seconds_is_ignored(void)
{
    boot_and_reach_normal();
    fw_ticks(20u, false, true);
    fw_ticks(3u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-HMI-004 */
static void test_firmware_short_press_silences_the_alarm_1_buzzer(void)
{
    boot_and_reach_normal();
    set_gas_level(ALARM_1_RAW);
    /* The filter (median of 3, then average of 8) needs 9 samples to reach the new level. */
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, 130000u));
    TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER));

    fw_ticks(5u, true, false);
    fw_ticks(3u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, 130000u));
    TEST_ASSERT_FALSE(hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER));
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
}

/* @verifies REQ-HMI-004 */
static void test_firmware_a_new_alarm_1_sounds_after_a_silenced_one(void)
{
    boot_and_reach_normal();
    set_gas_level(ALARM_1_RAW);
    fw_ticks(10u, false, false);
    fw_ticks(5u, true, false);     /* Short press: this ALARM_1 is silenced. */
    fw_ticks(3u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    /* The gas goes away: back to NORMAL. */
    set_gas_raw(CLEAN_RAW);
    fw_ticks(20u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    /* A new leak: the new ALARM_1 must sound, the old silence does not carry over. */
    set_gas_level(ALARM_1_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, 130000u));
    TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER));
}

/* @verifies REQ-HMI-005 */
static void test_firmware_long_press_in_alarm_2_resets_the_latch_when_gas_is_gone(void)
{
    boot_and_reach_normal();
    set_gas_level(ALARM_2_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    set_gas_raw(CLEAN_RAW);
    fw_ticks(15u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));

    fw_ticks(HOLD_LONG_TICKS, true, false);
    fw_ticks(3u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-HMI-006 */
static void test_firmware_long_press_in_normal_runs_the_functional_test(void)
{
    uint32_t i;
    bool went_low = false;

    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, true, false);
    TEST_ASSERT_TRUE(firmware_test_running(&fw));
    for (i = 0u; i < 100u; i++) {
        fw_tick(false, false);
        if (!hal_gpio_fake_level(HAL_GPIO_PIN_RELAY)) {
            went_low = true;
        }
    }
    /* The test releases the relay in its fifth second, then returns to NORMAL. */
    TEST_ASSERT_TRUE(went_low);
    TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_RELAY));
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-SAF-008 */
static void test_firmware_overrun_is_written_to_the_event_log(void)
{
    eventlog_entry_t entry;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_report_timing(&fw, true, false, 4500u));
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_OVERRUN, entry.code);
    TEST_ASSERT_EQUAL_UINT32(4u, entry.uptime_s);
}

/* @verifies REQ-SAF-008 */
static void test_firmware_three_overruns_latch_fault(void)
{
    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_report_timing(&fw, true, true, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_TIMING, fault_code_now());
}

/* @verifies REQ-SAF-009 */
static void test_firmware_stack_below_64_bytes_latches_fault(void)
{
    boot_and_reach_normal();
    hal_stack_fake_set_free(64u);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));

    hal_stack_fake_set_free(63u);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_STACK, fault_code_now());
}

/* @verifies REQ-NFR-002 */
static void test_firmware_null_arguments_are_rejected(void)
{
    bool energised = false;

    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_boot(NULL, HAL_RESET_POWER_ON, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_sample(NULL, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_output(NULL, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_relay_energised(&fw, NULL));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_inputs(NULL, 0u, false, false));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_health(NULL, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_report_display(NULL, false, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_report_timing(NULL, false, false, 0u));
    (void)energised;
}

/**
 * @brief Warm-up of the frozen-channel test, in seconds: 120 s, then the 60 s extension,
 * since the frozen MQ-5 reads 15 %LEL, between AL1 and AL2, at its end (REQ-ALM-007).
 */
#define FROZEN_WARMUP_S 180u
/** @brief Seconds from the start to the end of the stuck window of the frozen-channel test. */
#define FROZEN_STUCK_END_S 780u
/** @brief Samples of the frozen-channel test, one a second: warm-up, the stuck window, one minute more. */
#define FROZEN_TEST_SAMPLES 840u

/* @verifies REQ-SAF-003 REQ-ALM-007 */
static void test_firmware_frozen_channel_is_excluded_after_ten_minutes(void)
{
    uint32_t i;
    uint32_t stuck_s = DIAG_STUCK_MS;
    uint32_t extra_s = FIRMWARE_WARMUP_EXTRA_MS;
    uint32_t warmup_s = CONFIG_WARMUP_DEFAULT_S;
    uint32_t samples = FROZEN_STUCK_END_S;

    /* The literal macros above follow from the defaults: computed here in steps (MISRA 10.6, 10.7). */
    stuck_s /= FIRMWARE_MS_PER_S;
    extra_s /= FIRMWARE_MS_PER_S;
    warmup_s += extra_s;
    samples += 60u;
    TEST_ASSERT_EQUAL_UINT32(FROZEN_WARMUP_S, warmup_s);
    TEST_ASSERT_EQUAL_UINT32(FROZEN_STUCK_END_S, warmup_s + stuck_s);
    TEST_ASSERT_EQUAL_UINT32(FROZEN_TEST_SAMPLES, samples);
    boot_defaults();
    /* MQ-5 frozen at a plausible gas level; MQ-2 moves by 2 LSB, so it is not stuck. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_1_RAW));
    /* One sample a second keeps the test fast. */
    for (i = 0u; i < FROZEN_TEST_SAMPLES; i++) {
        uint16_t mq2_raw = CLEAN_RAW;

        if (((i % 2u) == 1u)) {
            mq2_raw = CLEAN_RAW_PLUS_2;
        }
        TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, mq2_raw));
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, i * FIRMWARE_MS_PER_S));
        if (i == (FROZEN_STUCK_END_S - 10u)) {
            /* Just before the stuck window ends: the frozen MQ-5 reading still holds ALARM_1. */
            TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
        }
    }
    /* Without the stuck check the frozen MQ-5 would keep ALARM_1 on. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/** @brief One sample a second for n seconds, from now_test on. */
static void sample_seconds(uint32_t n)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, now_test));
        now_test += FIRMWARE_MS_PER_S;
    }
}

/** @brief Seconds from the start until a channel steady from the start is stuck, plus one minute. */
#define STUCK_RUN_S (CONFIG_WARMUP_DEFAULT_S + (DIAG_STUCK_MS / FIRMWARE_MS_PER_S) + 60u)

/* SC-10b (docs/05): both sensors stuck in calm air, then one moves. */
/* @verifies REQ-SAF-003 REQ-SAF-007 */
static void test_firmware_both_channels_stuck_give_a_fault_that_ends_by_itself(void)
{
    bool energised = true;

    boot_defaults();
    /* Calm clean air: both channels steady for more than 10 min after the warm-up. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT + 20u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW));
    sample_seconds(STUCK_RUN_S);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
    /* The MQ-2 moves: it is in use again and the FAULT ends without a restart. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW + 5u));
    sample_seconds(1u);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/** @brief Both channels steady in clean air, run until both are stuck: a stuck-only FAULT. */
static void both_channels_stuck(void)
{
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT + 20u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW));
    sample_seconds(STUCK_RUN_S);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-007 */
static void test_firmware_adc_error_during_a_stuck_fault_latches_it(void)
{
    detector_fault_code_t code = DET_FAULT_NONE;

    both_channels_stuck();
    /* An ADC read error is a real fault, never calm air: the FAULT latches. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    sample_seconds(1u);
    TEST_ASSERT_EQUAL_INT(GG_OK, detector_fault_code(&fw.det, &code));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_INPUT, code);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW + 5u));
    sample_seconds(5u);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-007 REQ-SAF-001 */
static void test_firmware_gas_ending_a_stuck_fault_gives_the_alarm_with_the_usual_confirmation(void)
{
    bool energised = true;

    /* Decision of the author (2026-11-17, option X): the filter of a channel left
     * out keeps its history, so gas that ends a stuck FAULT is treated like gas
     * that starts in NORMAL: the FAULT ends, then the alarm follows once the
     * filtered value has been at AL1 for 3 samples. */
    both_channels_stuck();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_1_RAW));
    sample_seconds(1u);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));   /* One sample: not a leak yet. */
    sample_seconds(11u);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
}

/* @verifies REQ-SAF-007 REQ-LOG-001 */
static void test_firmware_stuck_fault_episode_is_logged(void)
{
    both_channels_stuck();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW + 5u));
    sample_seconds(1u);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_FAULT, (uint16_t)DET_FAULT_STUCK));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MODE_CHANGE, (uint16_t)DET_STATE_FAULT));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CHANNEL_RECOVERED, (uint16_t)FIRMWARE_CHANNEL_MQ2));
    assert_uptimes_not_after(now_test);
}

/* @verifies REQ-SAF-003 REQ-SAF-007 */
static void test_firmware_stuck_channel_with_the_other_open_latches_the_fault(void)
{
    boot_defaults();
    /* MQ-2 open circuit: a real fault. MQ-5 steady: stuck after 10 min. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT + 20u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, 0u));
    sample_seconds(STUCK_RUN_S);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    /* The MQ-5 moves again, but the open MQ-2 is a real fault: the FAULT stays latched. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CONFIG_ZERO_MQ5_DEFAULT + 30u));
    sample_seconds(5u);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/** @brief Loop passes in the 1 s between a bad bandgap measurement and its confirmation. */
#define BANDGAP_CONFIRM_TICKS 10u

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_out_of_tolerance_raises_fault(void)
{
    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    /* The next measurement is due 60 s later; it is out of tolerance, but not yet confirmed. */
    fw_ticks(600u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    /* Measured again 1 s later, still out of tolerance: the ADC fault. */
    fw_ticks(BANDGAP_CONFIRM_TICKS - 1u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/** @brief Number of BANDGAP entries in the whole event log. */
static uint8_t count_bandgap_entries(void)
{
    eventlog_entry_t entry;
    uint8_t slot;
    uint8_t count = 0u;

    for (slot = 0u; slot < EVENTLOG_ENTRIES; slot++) {
        if ((eventlog_read_slot(slot, &entry) == GG_OK) && (entry.code == EVENTLOG_BANDGAP)) {
            count++;
        }
    }
    return count;
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_out_of_tolerance_logs_its_raw_value_once(void)
{
    eventlog_entry_t entry;

    uint32_t at_ms = FIRMWARE_BANDGAP_FIRST_MS;

    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_BANDGAP, entry.code);
    TEST_ASSERT_EQUAL_UINT16(150u, entry.arg);
    TEST_ASSERT_EQUAL_UINT32(FIRMWARE_BANDGAP_FIRST_MS / FIRMWARE_MS_PER_S, entry.uptime_s);
    /* Still out of tolerance at the confirmation and at the next measurement: no second entry (REQ-LOG-003). */
    at_ms += FIRMWARE_BANDGAP_CONFIRM_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    at_ms += FIRMWARE_BANDGAP_PERIOD_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    TEST_ASSERT_EQUAL_UINT8(1u, count_bandgap_entries());
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_within_tolerance_logs_nothing(void)
{
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(DIAG_BANDGAP_NOMINAL));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_UINT8(0u, count_bandgap_entries());
}

/* @verifies REQ-SAF-004 */
static void test_firmware_failed_bandgap_read_is_logged_as_zero_and_raises_fault(void)
{
    eventlog_entry_t entry;

    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    hal_adc_fake_fail_bandgap(true);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_BANDGAP, entry.code);
    TEST_ASSERT_EQUAL_UINT16(0u, entry.arg);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_fault_latches_even_when_the_log_write_fails(void)
{
    bool energised = true;

    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    hal_eeprom_fake_fail_writes(true);
    /* The log entry is a diagnostic: its failure must not stop the fault (FMEA F44). */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS));
    /* The mode-change entry fails too, so the sample reports an error; the state is what matters. */
    (void)firmware_sample(&fw, now_test);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_is_logged_again_after_a_reset(void)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    /* Second boot on the same EEPROM: the first bad value of this boot is logged too. */
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_UINT8(2u, count_bandgap_entries());
}

/** @brief Running time that clears the start counter: the default warm-up, then 60 s outside it. */
#define START_CLEAR_MS (((uint32_t)CONFIG_WARMUP_DEFAULT_S * 1000u) + FIRMWARE_STABLE_RUN_MS)

/** @brief Start the firmware and run one loop pass, as a start cut short by a reset. */
static void short_start(void)
{
    boot_defaults();
    fw_tick(false, false);
}

/** @brief Run the given number of short starts on clean air. */
static void short_starts(uint8_t n)
{
    uint8_t i;

    set_gas_raw(CLEAN_RAW);
    for (i = 0u; i < n; i++) {
        short_start();
    }
}

/* @verifies REQ-SAF-011 */
static void test_firmware_fourth_short_start_enters_fault_and_logs_it(void)
{
    uint8_t i;
    bool energised = true;
    detector_fault_code_t code = DET_FAULT_NONE;

    set_gas_raw(CLEAN_RAW);
    for (i = 0u; i < FIRMWARE_SHORT_STARTS_MAX; i++) {
        short_start();
        TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    }
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, detector_fault_code(&fw.det, &code));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_RESET_LOOP, code);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_FAULT, (uint16_t)DET_FAULT_RESET_LOOP));
    /* Every start logs its reset, the fourth one included. */
    TEST_ASSERT_EQUAL_UINT8(FIRMWARE_SHORT_STARTS_MAX + 1u, count_entries(EVENTLOG_RESET, ANY_ARG));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_later_short_starts_stay_in_fault_and_log_each_start(void)
{
    /* Six short starts: the 4th, 5th and 6th are in FAULT; each one logs its reset,
     * its configuration source and the reset-loop fault (decision of the author). */
    short_starts(FIRMWARE_SHORT_STARTS_MAX + 3u);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_UINT8(3u, count_entries(EVENTLOG_FAULT, (uint16_t)DET_FAULT_RESET_LOOP));
    TEST_ASSERT_EQUAL_UINT8(FIRMWARE_SHORT_STARTS_MAX + 3u, count_entries(EVENTLOG_RESET, ANY_ARG));
    TEST_ASSERT_EQUAL_UINT8(FIRMWARE_SHORT_STARTS_MAX + 3u, count_entries(EVENTLOG_CONFIG, ANY_ARG));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_sixty_seconds_after_warmup_clear_the_start_count(void)
{
    uint8_t i;

    set_gas_raw(CLEAN_RAW);
    for (i = 0u; i < FIRMWARE_SHORT_STARTS_MAX; i++) {
        short_start();
    }
    /* The third start runs through its warm-up and 60 s more: the next start is a normal one. */
    fw_ticks(START_CLEAR_MS / TICK_MS, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_reset_loop_fault_clears_after_a_full_run_and_a_new_start(void)
{
    uint8_t i;

    set_gas_raw(CLEAN_RAW);
    for (i = 0u; i <= FIRMWARE_SHORT_STARTS_MAX; i++) {
        short_start();
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    fw_ticks(START_CLEAR_MS / TICK_MS, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_start_count_is_cleared_sixty_seconds_after_warmup_not_before(void)
{
    short_starts(FIRMWARE_SHORT_STARTS_MAX);
    /* 60 s from the start is not enough: the warm-up does not count (REQ-SAF-011). */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_STABLE_RUN_MS));
    /* 1 ms before the warm-up end plus 60 s: not cleared, the fourth start is still a loop. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, START_CLEAR_MS - 1u));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));

    hal_eeprom_fake_reset();
    short_starts(FIRMWARE_SHORT_STARTS_MAX);
    /* Exactly the warm-up end plus 60 s: cleared. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, START_CLEAR_MS));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_failed_clear_is_tried_again_at_the_next_check(void)
{
    short_starts(FIRMWARE_SHORT_STARTS_MAX);
    hal_eeprom_fake_fail_writes(true);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, START_CLEAR_MS));
    hal_eeprom_fake_fail_writes(false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, START_CLEAR_MS + 1000u));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_start_counter_fits_after_the_log_and_a_write_error_fails_the_boot(void)
{
    /* The counter (2 bytes) sits after the last log entry and inside the EEPROM. */
    TEST_ASSERT_EQUAL_UINT32(1019u, FIRMWARE_ADDR_START_COUNT);
    TEST_ASSERT_TRUE((FIRMWARE_ADDR_START_COUNT + 2u) <= HAL_EEPROM_SIZE);
    hal_eeprom_fake_fail_writes(true);
    /* main.c then arms the watchdog without kicking it: the board restarts with the relay low. */
    TEST_ASSERT_NOT_EQUAL(GG_OK, firmware_boot(&fw, HAL_RESET_POWER_ON, 0u));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_start_count_stays_at_its_maximum_in_a_long_loop(void)
{
    static const uint8_t full[2] = { 255u, 0u };   /* Count 255 and its complement. */
    uint8_t stored[2] = { 0u, 0u };

    TEST_ASSERT_EQUAL_INT(GG_OK, hal_eeprom_write(FIRMWARE_ADDR_START_COUNT, full, 2u));
    short_starts(1u);
    /* No wrap to 0: the start is still a loop start, in FAULT with the relay off. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_eeprom_read(FIRMWARE_ADDR_START_COUNT, stored, 2u));
    TEST_ASSERT_EQUAL_UINT8(255u, stored[0]);
    TEST_ASSERT_EQUAL_UINT8(0u, stored[1]);
}

/* @verifies REQ-SAF-011 */
static void test_firmware_start_count_clear_follows_the_stored_warmup(void)
{
    config_t cfg;

    TEST_ASSERT_EQUAL_INT(GG_OK, config_defaults(&cfg));
    cfg.warmup_s = 600u;
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    short_starts(FIRMWARE_SHORT_STARTS_MAX);
    /* 600 s of warm-up then 60 s: 659.999 s does not clear, 660 s does. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, 660000u - 1u));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));

    hal_eeprom_fake_reset();
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    short_starts(FIRMWARE_SHORT_STARTS_MAX);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, 660000u));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-SAF-011 */
static void test_firmware_corrupted_start_count_is_read_as_zero(void)
{
    static const uint8_t garbage[2] = { 7u, 7u };   /* The second byte is not the complement. */

    TEST_ASSERT_EQUAL_INT(GG_OK, hal_eeprom_write(FIRMWARE_ADDR_START_COUNT, garbage, 2u));
    set_gas_raw(CLEAN_RAW);
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-HMI-003 */
static void test_firmware_alarm_2_buzzer_beeps_four_times_a_second_at_the_output_rate(void)
{
    uint32_t i;
    uint32_t steps = FIRMWARE_OUTPUT_STEPS_PER_S;
    uint8_t edges = 0u;
    bool prev = false;

    boot_and_reach_normal();
    set_gas_level(ALARM_2_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    /* now_test is a multiple of 250 ms here: the pattern starts with a beep. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, now_test));
    prev = hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER);
    for (i = 0u; i < steps; i++) {
        now_test += FIRMWARE_OUTPUT_PERIOD_MS;
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, now_test));
        if (hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER) && !prev) {
            edges++;
        }
        prev = hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER);
    }
    TEST_ASSERT_EQUAL_UINT8(4u, edges);
}

/** @brief Time of the first sample of the channel fault test, inside the warm-up. */
#define CHANNEL_FAULT_AT_MS 50000u

/* @verifies REQ-SAF-002 REQ-LOG-002 */
static void test_firmware_channel_fault_is_logged_once(void)
{
    uint8_t i;
    eventlog_entry_t entry;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW));
    /* MQ-5 open circuit: the range fault is set after 5 samples, and is logged once. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 0u));
    for (i = 0u; i < 8u; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, CHANNEL_FAULT_AT_MS + ((uint32_t)i * FIRMWARE_OUTPUT_PERIOD_MS)));
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_CHANNEL_FAULT, entry.code);
    TEST_ASSERT_EQUAL_UINT16(0u, entry.arg);
    TEST_ASSERT_EQUAL_UINT32(CHANNEL_FAULT_AT_MS / FIRMWARE_MS_PER_S, entry.uptime_s);
    TEST_ASSERT_EQUAL_INT(GG_ERR_CRC, eventlog_read_slot(3u, &entry));
}

/* @verifies REQ-HMI-001 */
static void test_firmware_missing_display_is_logged(void)
{
    eventlog_entry_t entry;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_report_display(&fw, true, 0u));
    TEST_ASSERT_EQUAL_INT(GG_ERR_CRC, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_report_display(&fw, false, 3000u));
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_DISPLAY_FAULT, entry.code);
    TEST_ASSERT_EQUAL_UINT32(3u, entry.uptime_s);
}

/* @verifies REQ-SAF-002 */
static void test_firmware_channel_recovery_is_logged(void)
{
    uint32_t i;
    eventlog_entry_t entry;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 0u));
    for (i = 0u; i < 6u; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, i * TICK_MS));
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(2u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_CHANNEL_FAULT, entry.code);
    /* The MQ-5 reads clean again: after 60 s of valid samples the channel is back. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, CLEAN_RAW));
    for (i = 6u; i < (6u + DIAG_RECOVER_SAMPLES); i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, i * TICK_MS));
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(3u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_CHANNEL_RECOVERED, entry.code);
    TEST_ASSERT_EQUAL_UINT16(0u, entry.arg);
    assert_uptimes_not_after((i - 1u) * TICK_MS);
}

/** @brief Steps of the main loop in the 10 minutes of MAINTENANCE. */
#define MAINT_TICKS (FIRMWARE_MAINT_MAX_MS / TICK_MS)

/** @brief Expected argument of a PEAK entry: channel index and peak in 0.1 %LEL. */
static uint16_t peak_arg(uint8_t ch, uint16_t peak)
{
    return (uint16_t)(((uint16_t)ch << EVENTLOG_PEAK_CHANNEL_SHIFT) | peak);
}

/**
 * @brief From NORMAL, a 3 s touch, gas on each sensor, then clean air until MAINTENANCE ends.
 *
 * The clean value changes by 2 LSB half-way, so no channel is seen as stuck.
 */
static void maintenance_with_gas(uint16_t mq5_raw, uint16_t mq2_raw)
{
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, mq5_raw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, mq2_raw));
    fw_ticks(20u, false, false);
    set_gas_raw(CLEAN_RAW_PLUS_2);
    fw_ticks(MAINT_TICKS / 2u, false, false);
    set_gas_raw(CLEAN_RAW);
    fw_ticks(MAINT_TICKS / 2u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-LOG-001 REQ-HMI-010 */
static void test_firmware_maintenance_end_logs_the_peak_of_each_channel(void)
{
    boot_and_reach_normal();
    maintenance_with_gas(MQ5_ALARM_1_RAW, MQ2_ALARM_2_RAW);
    /* MQ-5: 15 %LEL, MQ-2: 30 %LEL, each after its zero offset. */
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ5, (uint16_t)mq5_level_of(MQ5_ALARM_1_RAW))));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ2, ALARM_2_RAW)));
}

/* @verifies REQ-LOG-001 */
static void test_firmware_each_maintenance_starts_a_new_peak(void)
{
    boot_and_reach_normal();
    maintenance_with_gas(MQ5_ALARM_1_RAW, MQ2_ALARM_2_RAW);
    /* Second test, the MQ-2 only: the MQ-5 peak of the first test is not carried over. */
    maintenance_with_gas(CLEAN_RAW, MQ2_ALARM_1_RAW);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ5, (uint16_t)mq5_level_of(MQ5_ALARM_1_RAW))));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ2, ALARM_1_RAW)));
    /* The MQ-5 saw only clean air in the second test: its new peak starts from 0. */
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ5, 0u)));
    TEST_ASSERT_EQUAL_UINT8(4u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
}

/* @verifies REQ-LOG-001 REQ-SAF-008 */
static void test_firmware_peaks_are_logged_one_per_sample_after_the_mode_change(void)
{
    uint32_t guard = 0u;

    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    while ((firmware_state(&fw) == DET_STATE_MAINTENANCE) && (guard < (2u * MAINT_TICKS))) {
        set_gas_raw(((guard % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2);
        fw_tick(false, false);
        guard++;
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    /* The sample that ends MAINTENANCE writes only its MODE entry; each next sample writes one PEAK. */
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
    TEST_ASSERT_EQUAL_UINT32((now_test - TICK_MS) / FIRMWARE_MS_PER_S, uptime_of(EVENTLOG_MAINT_PEAK));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_UINT8(2u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
    assert_uptimes_not_after(now_test);
}

/* @verifies REQ-LOG-001 REQ-SAF-007 */
static void test_firmware_a_failed_peak_write_does_not_stop_the_sample(void)
{
    uint32_t guard = 0u;

    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    while ((firmware_state(&fw) == DET_STATE_MAINTENANCE) && (guard < (2u * MAINT_TICKS))) {
        set_gas_raw(((guard % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2);
        fw_tick(false, false);
        guard++;
    }
    hal_eeprom_fake_fail_writes(true);
    /* The PEAK writes fail: each sample still returns GG_OK (checked in fw_tick). */
    fw_ticks(3u, false, false);
    hal_eeprom_fake_fail_writes(false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-LOG-001 REQ-LOG-003 */
static void test_firmware_no_peak_is_logged_outside_maintenance(void)
{
    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_1_RAW));
    fw_ticks(20u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
}

/** @brief Raw value of the temperature input at about 25 degC (Grove Temperature Sensor v1.2, buffered output). */
#define TEMP_ROOM_RAW 512u
/** @brief Raw values just below 0 degC and just under 50 degC (about -0.7 and +48.8 degC, bench conversion). */
#define TEMP_MINUS_1_RAW 210u
#define TEMP_PLUS_49_RAW 760u
/** @brief Raw value of the temperature input below 0 degC: valid for the sensor, out of the range of a room. */
#define TEMP_BELOW_ZERO_RAW 190u

/* @verifies REQ-FUN-004 REQ-LOG-005 */
static void test_firmware_status_reports_the_raw_inputs_and_a_valid_temperature(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, TEMP_ROOM_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW_PLUS_2));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DET_STATE_NORMAL, snap.state);
    TEST_ASSERT_EQUAL_UINT16(CLEAN_RAW, snap.raw_mq5);
    TEST_ASSERT_EQUAL_UINT16(CLEAN_RAW_PLUS_2, snap.raw_mq2);
    TEST_ASSERT_EQUAL_UINT16(TEMP_ROOM_RAW, snap.raw_temp);
    TEST_ASSERT_TRUE(snap.temp_valid);
}

/* @verifies REQ-FUN-004 */
static void test_firmware_temperature_outside_its_range_or_unread_is_invalid(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    /* Thermistor open: the 100 kOhm resistor of the module pulls the output near 0. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MIN - 1u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MAX + 1u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, TEMP_ROOM_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_TEMP, true));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_TEMP, false));
    /* A faulty temperature input is never a gas fault: the detector stays in NORMAL. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-FUN-004 */
static void test_firmware_valid_temperature_does_not_move_the_gas_reading_while_the_coefficient_is_zero(void)
{
    cli_status_t cold;
    cli_status_t warm;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MIN));
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &cold));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MAX));
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &warm));
    TEST_ASSERT_TRUE(cold.temp_valid && warm.temp_valid);
    TEST_ASSERT_EQUAL_INT16(cold.conc, warm.conc);
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_status(NULL, &warm));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_status(&fw, NULL));
}

/** @brief MQ-5 above AL2 with the temperature input in a given state: ALARM_2 and the relay off. */
static void expect_alarm_2_with_temperature(uint16_t temp_raw, bool temp_fails)
{
    bool energised = true;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, temp_raw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_TEMP, temp_fails));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_2_RAW));
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_TEMP, false));
}

/* @verifies REQ-FUN-004 REQ-ALM-001 */
static void test_firmware_faulty_temperature_never_holds_back_an_alarm(void)
{
    /* Read error, open thermistor, shorted thermistor: the alarm comes all the same. */
    expect_alarm_2_with_temperature(TEMP_ROOM_RAW, true);
    expect_alarm_2_with_temperature(FIRMWARE_TEMP_RAW_MIN - 1u, false);
    expect_alarm_2_with_temperature(FIRMWARE_TEMP_RAW_MAX + 1u, false);
}

/* @verifies REQ-FUN-004 */
static void test_firmware_unplugged_or_freezing_temperature_is_invalid(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    /* Unplugged: the pull-down on A3 (HW-005) holds the input at 0. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, 0u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
    /* Below 0 degC: no room the detector protects is that cold, so the reading is not trusted. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, TEMP_BELOW_ZERO_RAW));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
}

/* @verifies REQ-FUN-004 */
static void test_firmware_temperature_range_is_zero_to_fifty_degrees(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    /* About -1 degC: below the range of a room, not trusted. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, TEMP_MINUS_1_RAW));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
    /* About +49 degC: still a valid room temperature. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, TEMP_PLUS_49_RAW));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_TRUE(snap.temp_valid);
}

/** @brief Read the reset entry written by a boot with this cause (first slot of a blank log). */
static uint16_t reset_arg_after_boot(hal_reset_cause_t cause)
{
    eventlog_entry_t entry;

    hal_eeprom_fake_reset();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_boot(&fw, cause, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, eventlog_read_slot(0u, &entry));
    TEST_ASSERT_EQUAL_INT(EVENTLOG_RESET, entry.code);
    return entry.arg;
}

/* @verifies REQ-SAF-006 */
static void test_firmware_watchdog_and_brown_out_resets_are_logged_with_their_cause(void)
{
    TEST_ASSERT_EQUAL_UINT16((uint16_t)HAL_RESET_WATCHDOG, reset_arg_after_boot(HAL_RESET_WATCHDOG));
    TEST_ASSERT_EQUAL_UINT16((uint16_t)HAL_RESET_BROWN_OUT, reset_arg_after_boot(HAL_RESET_BROWN_OUT));
}

/* @verifies REQ-SAF-006 */
static void test_firmware_every_reset_cause_is_logged_even_the_unknown_one(void)
{
    TEST_ASSERT_EQUAL_UINT16((uint16_t)HAL_RESET_EXTERNAL, reset_arg_after_boot(HAL_RESET_EXTERNAL));
    /* Several flags or none: logged as unknown, never dropped (a hidden watchdog reset). */
    TEST_ASSERT_EQUAL_UINT16((uint16_t)HAL_RESET_UNKNOWN, reset_arg_after_boot(HAL_RESET_UNKNOWN));
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_is_measured_after_60_s_not_before(void)
{
    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    fw_ticks((FIRMWARE_BANDGAP_PERIOD_MS / TICK_MS) - 1u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));   /* 59.9 s: not due yet. */
    /* The log entry is written at the first bad measurement: it shows when it ran. */
    TEST_ASSERT_EQUAL_UINT8(0u, count_bandgap_entries());
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));   /* 60 s: measured, out of tolerance. */
    TEST_ASSERT_EQUAL_UINT8(1u, count_bandgap_entries());
    fw_ticks(BANDGAP_CONFIRM_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));   /* 61 s: confirmed. */
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_at_the_tolerance_edges_raises_no_fault(void)
{
    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(DIAG_BANDGAP_NOMINAL - 22u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_ticks(FIRMWARE_BANDGAP_PERIOD_MS / TICK_MS, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(DIAG_BANDGAP_NOMINAL + 22u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    /* Neither edge is a bad measurement: nothing logged, so neither was even suspect. */
    TEST_ASSERT_EQUAL_UINT8(0u, count_bandgap_entries());
}

/* @verifies REQ-HMI-008 */
static void test_firmware_touch_of_3_s_is_ignored_and_3_2_s_enters_maintenance(void)
{
    /* The test loop runs every 100 ms: the debounce accepts the touch one step
     * after it starts, the 3 s count from there, and the request is acted on at
     * the next sample. So 30 steps held (3.0 s) are one step short, 32 are enough. */
    boot_and_reach_normal();
    fw_ticks(30u, false, true);
    fw_ticks(3u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    fw_ticks(32u, false, true);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
}

/* @verifies REQ-HMI-008 */
static void test_firmware_touch_during_an_alarm_does_not_hide_it(void)
{
    boot_and_reach_normal();
    set_gas_level(ALARM_1_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
}

/**
 * @brief n loop steps in clean air that moves by 2 LSB every step, as a live sensor does.
 *
 * Ten minutes of a perfectly flat value would trip the stuck-sensor check
 * (REQ-SAF-003) and hide what the test looks at.
 */
static void fw_ticks_live_air(uint32_t n, bool touch)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        set_gas_raw(((i % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2);
        fw_tick(false, touch);
    }
}

/* @verifies REQ-HMI-010 */
static void test_firmware_maintenance_ends_after_ten_minutes_not_before(void)
{
    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    fw_ticks_live_air((FIRMWARE_MAINT_MAX_MS / TICK_MS) - 20u, false);   /* About 598 s after the start. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    fw_ticks_live_air(40u, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-HMI-010 */
static void test_firmware_touch_held_during_maintenance_does_not_extend_it(void)
{
    /* A finger left on the sensor (or a stuck touch input) must not keep the
     * alarms inhibited past 10 minutes. */
    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    fw_ticks_live_air((FIRMWARE_MAINT_MAX_MS / TICK_MS) + 20u, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-FUN-004 */
static void test_firmware_temperature_valid_range_ends_exactly_at_217_and_769(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MIN));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_TRUE(snap.temp_valid);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MIN - 1u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MAX));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_TRUE(snap.temp_valid);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_TEMP, FIRMWARE_TEMP_RAW_MAX + 1u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_FALSE(snap.temp_valid);
}

/* @verifies REQ-FUN-001 */
static void test_firmware_each_sample_reads_both_gas_channels(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 400u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, 300u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_EQUAL_UINT16(400u, snap.raw_mq5);
    TEST_ASSERT_EQUAL_UINT16(300u, snap.raw_mq2);
    /* The next sample sees new values on both channels at once, none is skipped. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 410u));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, 310u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_EQUAL_UINT16(410u, snap.raw_mq5);
    TEST_ASSERT_EQUAL_UINT16(310u, snap.raw_mq2);
}

/* @verifies REQ-SAF-009 */
static void test_firmware_low_stack_during_warmup_is_a_fault(void)
{
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    fw_ticks(10u, false, false);
    hal_stack_fake_set_free(FIRMWARE_STACK_MIN_FREE - 1u);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-009 */
static void test_firmware_low_stack_during_maintenance_is_a_fault(void)
{
    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    hal_stack_fake_set_free(0u);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-009 */
static void test_firmware_plenty_of_stack_never_faults(void)
{
    boot_and_reach_normal();
    hal_stack_fake_set_free(UINT16_MAX);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, now_test));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-HMI-009 */
static void test_firmware_gas_is_shown_during_maintenance_but_not_output(void)
{
    bool energised = false;

    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    set_gas_level(ALARM_2_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT16((gg_conc_t)ALARM_2_RAW, firmware_concentration(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_TRUE(energised);
    TEST_ASSERT_FALSE(hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER));
}

/* @verifies REQ-HMI-005 REQ-HMI-006 */
static void test_firmware_long_press_in_alarm_1_neither_resets_nor_starts_the_test(void)
{
    boot_and_reach_normal();
    set_gas_level(ALARM_1_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    fw_ticks(HOLD_LONG_TICKS, true, false);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
}

/* @verifies REQ-HMI-006 */
static void test_firmware_long_press_in_fault_never_energises_the_relay(void)
{
    uint32_t i;

    /* Both channels shorted: FAULT. A long press must not run a test that
     * would put the relay back on the healthy side. */
    boot_and_reach_normal();
    set_gas_raw(1020u);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    for (i = 0u; i < (HOLD_LONG_TICKS + 80u); i++) {
        fw_tick(i < HOLD_LONG_TICKS, false);
        TEST_ASSERT_FALSE(hal_gpio_fake_level(HAL_GPIO_PIN_RELAY));
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/** @brief A short press of 0.3 s, then 0.2 s released (debounced, well under 1 s). */
static void short_press(void)
{
    fw_ticks(3u, true, false);
    fw_ticks(2u, false, false);
}

/** @brief Buzzer pin after an output step at the next start of a 4 Hz "on" phase. */
static bool buzzer_sounds_now(void)
{
    uint32_t t = now_test;

    while ((t % 500u) != 0u) {
        t++;
    }
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_output(&fw, t));
    return hal_gpio_fake_level(HAL_GPIO_PIN_BUZZER);
}

/* @verifies REQ-HMI-004 */
static void test_firmware_short_presses_cannot_keep_alarm_2_quiet_past_60_s(void)
{
    uint8_t i;

    boot_and_reach_normal();
    set_gas_level(ALARM_2_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    short_press();
    fw_ticks(95u, false, false);
    TEST_ASSERT_FALSE(buzzer_sounds_now());   /* About 10 s after the press: silenced. */
    /* A press every 10 s for 80 s: the silence must still end 60 s after the first one. */
    for (i = 0u; i < 7u; i++) {
        short_press();
        fw_ticks(95u, false, false);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    TEST_ASSERT_TRUE(buzzer_sounds_now());
}

/* @verifies REQ-HMI-004 REQ-SAF-007 */
static void test_firmware_alarm_2_back_from_a_stuck_fault_gets_a_new_silence(void)
{
    /* Decision of the author (2026-11-17): a change of state, FAULT included,
     * starts a new silence. ALARM_2, its 60 s used, then 10 min of flat sensors
     * (stuck-only FAULT), then a sensor moves: ALARM_2 again, and a press gives
     * 60 s of silence again. The relay stays off all along. */
    bool energised = true;

    boot_and_reach_normal();
    set_gas_level(ALARM_2_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    short_press();
    fw_ticks(700u, false, false);   /* 70 s: the 60 s are used. */
    TEST_ASSERT_TRUE(buzzer_sounds_now());
    fw_ticks(6000u, false, false);  /* 10 more minutes of a flat reading. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    set_gas_level(ALARM_2_RAW + 5u);
    fw_ticks(2u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
    short_press();
    fw_ticks(95u, false, false);
    TEST_ASSERT_FALSE(buzzer_sounds_now());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_FALSE(energised);
}

/* @verifies REQ-FUN-002 REQ-SAF-007 */
static void test_firmware_spike_that_ends_a_stuck_fault_raises_no_alarm(void)
{
    /* Both channels flat for 10 min: stuck-only FAULT. Then one wild sample
     * (1017, just below the short-circuit rail) on the MQ-5, then clean air.
     * The spike ends the stuck fault, but it must not reach the alarm logic. */
    uint8_t i;

    boot_and_reach_normal();
    fw_ticks(6100u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 1017u));
    fw_tick(false, false);
    for (i = 0u; i < 20u; i++) {
        set_gas_raw(((i % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2);
        fw_tick(false, false);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_1);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_2);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-FUN-002 REQ-SAF-003 */
static void test_firmware_spike_on_a_channel_coming_back_from_stuck_raises_no_alarm(void)
{
    /* Only the MQ-5 is flat (the MQ-2 moves): the MQ-5 alone is left out. One
     * wild sample on it brings it back; it must not raise an alarm. */
    uint32_t i;

    boot_and_reach_normal();
    for (i = 0u; i < 6100u; i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2,
                                                            ((i % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2));
        fw_tick(false, false);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 1017u));
    fw_tick(false, false);
    for (i = 0u; i < 20u; i++) {
        set_gas_raw(((i % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2);
        fw_tick(false, false);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-FUN-002 REQ-SAF-002 */
static void test_firmware_spike_right_after_a_rail_reading_raises_no_alarm(void)
{
    /* A bouncing contact: one reading at the short-circuit rail, then one wild
     * reading just below it (1017), then clean air. The rail reading is left out
     * and must not wipe the filter history, so the median still removes 1017. */
    uint8_t i;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, DIAG_SHORT_MIN));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 1017u));
    fw_tick(false, false);
    for (i = 0u; i < 20u; i++) {
        set_gas_raw(CLEAN_RAW);
        fw_tick(false, false);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_1);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_2);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-SAF-002 REQ-FUN-002 */
static void test_firmware_gas_during_range_recovery_is_ignored_then_seen_at_recovery(void)
{
    /* The MQ-5 reads open circuit long enough for a range fault, then reads gas
     * above AL2 while it recovers. Until the 600 valid samples are done it stays
     * out (negative case); from the recovery sample on, its filter already holds
     * the gas, so ALARM_2 follows after the usual 3 samples (no hidden gas). */
    uint32_t i;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 0u));
    fw_ticks(DIAG_RANGE_SAMPLES + 1u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_2_RAW));
    for (i = 0u; i < (DIAG_RECOVER_SAMPLES - 1u); i++) {
        TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2,
                                                            ((i % 2u) == 0u) ? CLEAN_RAW : CLEAN_RAW_PLUS_2));
        fw_tick(false, false);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_1);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_2);
    }
    fw_ticks(DETECTOR_ENTER_SAMPLES, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
}

/* @verifies REQ-FUN-002 */
static void test_firmware_spike_right_after_a_read_error_raises_no_alarm(void)
{
    /* One failed read on the MQ-5, then one wild reading (1017), then clean air.
     * The failed read is left out and must not wipe the filter history, so the
     * median still removes 1017. */
    uint8_t i;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, 1017u));
    fw_tick(false, false);
    for (i = 0u; i < 20u; i++) {
        set_gas_raw(CLEAN_RAW);
        fw_tick(false, false);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_1);
        TEST_ASSERT_TRUE(firmware_state(&fw) != DET_STATE_ALARM_2);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-HMI-008 */
static void test_firmware_touch_refused_for_gas_and_still_held_never_enters_maintenance(void)
{
    /* The touch is held from clean air. Gas exactly at AL1 arrives so that the
     * filtered value reaches AL1 on the sample that takes the request (32nd step,
     * see the 3.2 s test) and on the next one only: no alarm, request refused.
     * The gas then goes and the touch is still held: one touch asks once, so
     * MAINTENANCE never starts. */
    bool energised = false;

    boot_and_reach_normal();
    fw_ticks(24u, false, true);
    set_gas_level((uint16_t)DETECTOR_AL1_DEFAULT);
    fw_ticks(9u, false, true);
    TEST_ASSERT_TRUE(firmware_concentration(&fw) >= DETECTOR_AL1_DEFAULT);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    set_gas_raw(CLEAN_RAW);
    fw_ticks(20u, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &energised));
    TEST_ASSERT_TRUE(energised);
}

/* @verifies REQ-LOG-001 */
static void test_firmware_touch_right_after_maintenance_keeps_its_peaks(void)
{
    /* A touch held from step 0 is taken on step TOUCH_ACCEPT_STEP (see the 3.2 s
     * test) and MAINTENANCE ends MAINT_TICKS steps later. A second touch held
     * from step MAINT_TICKS is taken on that same last step, right after the
     * end, while the peaks of the gas test still wait to be logged. They must
     * be logged as measured, not as 0. */
    uint32_t gas_ticks = 20u;
    uint32_t half_ticks = FIRMWARE_MAINT_MAX_MS;

    half_ticks = half_ticks / TICK_MS;
    half_ticks = half_ticks / 2u;
    boot_and_reach_normal();
    fw_ticks(HOLD_LONG_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, MQ5_ALARM_1_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, MQ2_ALARM_2_RAW));
    fw_ticks(gas_ticks, false, false);
    set_gas_raw(CLEAN_RAW_PLUS_2);
    fw_ticks(half_ticks - HOLD_LONG_TICKS - gas_ticks, false, false);
    set_gas_raw(CLEAN_RAW);
    fw_ticks(half_ticks, false, false);
    /* Step MAINT_TICKS on: the second touch. Its acceptance step is the last
     * step of MAINTENANCE, so the bug window is pinned exactly. */
    fw_ticks(TOUCH_ACCEPT_STEP, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    fw_tick(false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_TRUE(fw.maint_pending);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_MAINT_PEAK, ANY_ARG));
    fw_ticks(FIRMWARE_CHANNELS + 1u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ5, (uint16_t)mq5_level_of(MQ5_ALARM_1_RAW))));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ2, ALARM_2_RAW)));
}

/* @verifies REQ-SAF-002 REQ-LOG-001 */
static void test_firmware_repeated_read_errors_on_one_channel_are_a_logged_channel_fault(void)
{
    /* The MQ-5 read fails every sample while the MQ-2 reads clean air. After
     * five failures in a row the MQ-5 is a faulty channel and it is logged; the
     * MQ-2 alone keeps the detector in NORMAL (REQ-FUN-005). */
    bool faulty = false;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    fw_ticks(DIAG_RANGE_SAMPLES - 1u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CHANNEL_FAULT, ANY_ARG));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CHANNEL_FAULT, FIRMWARE_CHANNEL_MQ5));
    TEST_ASSERT_EQUAL_INT(GG_OK, diag_is_faulty(&fw.diag[FIRMWARE_CHANNEL_MQ5], &faulty));
    TEST_ASSERT_TRUE(faulty);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/* @verifies REQ-SAF-002 */
static void test_firmware_read_error_fault_recovers_after_sixty_seconds_of_good_reads(void)
{
    bool faulty = true;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    fw_ticks(DIAG_RANGE_SAMPLES, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    fw_ticks(DIAG_RECOVER_SAMPLES, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, diag_is_faulty(&fw.diag[FIRMWARE_CHANNEL_MQ5], &faulty));
    TEST_ASSERT_FALSE(faulty);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CHANNEL_RECOVERED, FIRMWARE_CHANNEL_MQ5));
}

/* @verifies REQ-SAF-002 */
static void test_firmware_four_read_errors_are_no_channel_fault(void)
{
    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    fw_ticks(DIAG_RANGE_SAMPLES - 1u, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    fw_ticks(DIAG_RANGE_SAMPLES, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CHANNEL_FAULT, ANY_ARG));
}

/* @verifies REQ-SAF-007 REQ-SAF-002 */
static void test_firmware_read_errors_on_both_channels_latch_the_fault_at_once(void)
{
    /* A whole-ADC failure: both gas reads fail. The input FAULT latches at the
     * first sample; each channel is logged after 5 failed reads; good reads
     * later do not end the FAULT (only a restart does). */
    detector_fault_code_t code = DET_FAULT_NONE;

    boot_and_reach_normal();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ2, true));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, detector_fault_code(&fw.det, &code));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_INPUT, code);
    fw_ticks(DIAG_RANGE_SAMPLES - 1u, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CHANNEL_FAULT, FIRMWARE_CHANNEL_MQ5));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CHANNEL_FAULT, FIRMWARE_CHANNEL_MQ2));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ2, false));
    fw_ticks(DIAG_RECOVER_SAMPLES + 10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-HMI-008 */
static void test_firmware_touch_with_gas_between_the_clear_level_and_al1_is_refused(void)
{
    /* Steady gas at 9.0 %LEL: below AL1, so no alarm, but above the clear level
     * (8.0 %LEL): a 3.5 s touch does not start MAINTENANCE. */
    boot_and_reach_normal();
    set_gas_level(90u);
    fw_ticks(20u, false, false);
    TEST_ASSERT_EQUAL_INT(90, firmware_concentration(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    fw_ticks(HOLD_LONG_TICKS, false, true);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/** @brief Loop passes of the default 120 s warm-up: the next pass is the first one at its end. */
#define WARMUP_TICKS 1200u
/** @brief Loop passes of the 60 s warm-up extension (REQ-ALM-007). */
#define WARMUP_EXTRA_TICKS 600u
/** @brief Gas level just above AL1 (10.4 %LEL), as read on the board after two days unpowered. */
#define COLD_SENSOR_LEVEL 104u
/** @brief Loop passes that are enough for the filter to follow a step of the input. */
#define FILTER_SETTLE_TICKS 20u

/**
 * @brief Boot on the given gas level and run the whole default warm-up, up to its last pass.
 * @param level  Gas level on both channels, in 0.1 %LEL above each zero offset.
 */
static void warmup_on_gas(uint16_t level)
{
    TEST_ASSERT_EQUAL_UINT32((uint32_t)CONFIG_WARMUP_DEFAULT_S * FIRMWARE_MS_PER_S, WARMUP_TICKS * TICK_MS);
    TEST_ASSERT_EQUAL_UINT32(FIRMWARE_WARMUP_EXTRA_MS, WARMUP_EXTRA_TICKS * TICK_MS);
    boot_defaults();
    set_gas_level(level);
    fw_ticks(WARMUP_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
}

/* @verifies REQ-ALM-007 REQ-ALM-006 */
static void test_firmware_gas_above_al1_at_warmup_end_extends_it_by_one_minute(void)
{
    /* The bench case: a cold sensor still reads 10.4 %LEL at the end of the warm-up.
     * The warm-up goes on for 60 s, alarms still inhibited, and the display is told. */
    uint32_t i;

    warmup_on_gas(COLD_SENSOR_LEVEL);
    for (i = 0u; i < WARMUP_EXTRA_TICKS; i++) {
        fw_tick(false, false);
        TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
        TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    }
    /* Still above AL1 when the minute is over: the warm-up ends and ALARM_1 follows after 3 samples. */
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
    fw_ticks(DETECTOR_ENTER_SAMPLES - 1u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
}

/* @verifies REQ-ALM-007 */
static void test_firmware_warmup_extension_ends_as_soon_as_the_gas_falls_below_al1(void)
{
    uint32_t i;

    warmup_on_gas(COLD_SENSOR_LEVEL);
    fw_tick(false, false);
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    set_gas_raw(CLEAN_RAW);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
    /* Alarms work again: no alarm on clean air, ALARM_1 on gas after 3 samples. */
    for (i = 0u; i < 50u; i++) {
        fw_tick(false, false);
        TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    }
    set_gas_level(ALARM_1_RAW);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
}

/* @verifies REQ-ALM-007 */
static void test_firmware_warmup_is_not_extended_again_after_an_early_end(void)
{
    /* Gas falls below AL1 during the extension, then rises again: the warm-up has
     * ended and is not extended a second time, so ALARM_1 follows. */
    warmup_on_gas(COLD_SENSOR_LEVEL);
    fw_tick(false, false);
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    set_gas_raw(CLEAN_RAW);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    set_gas_level(COLD_SENSOR_LEVEL);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
}

/* @verifies REQ-ALM-007 REQ-ALM-006 */
static void test_firmware_clean_air_at_warmup_end_is_no_extension(void)
{
    warmup_on_gas(10u);   /* 1 %LEL, above the open-circuit limit. */
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
}

/* @verifies REQ-ALM-007 */
static void test_firmware_warmup_extension_starts_at_al1_not_below(void)
{
    /* Limits: 9.9 %LEL ends the warm-up on time, 10.0 %LEL (AL1) extends it. */
    warmup_on_gas((uint16_t)CONFIG_AL1_DEFAULT - 1u);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));

    hal_eeprom_fake_reset();
    warmup_on_gas((uint16_t)CONFIG_AL1_DEFAULT);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
}

/* @verifies REQ-ALM-007 REQ-ALM-002 */
static void test_firmware_gas_at_al2_at_warmup_end_alarms_without_extension(void)
{
    /* A strong leak at power-on is never delayed: at AL2 the warm-up ends on time
     * and ALARM_2 follows after 3 samples. Just below AL2 the warm-up is extended.
     * The exact limit is set on the MQ-2 (gain one in both builds, see mq5_raw_for). */
    boot_defaults();
    set_mq2_level_only((uint16_t)CONFIG_AL2_DEFAULT);
    fw_ticks(WARMUP_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT((gg_conc_t)CONFIG_AL2_DEFAULT, firmware_concentration(&fw));
    fw_tick(false, false);
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
    fw_ticks(DETECTOR_ENTER_SAMPLES - 1u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));

    hal_eeprom_fake_reset();
    boot_defaults();
    set_mq2_level_only((uint16_t)CONFIG_AL2_DEFAULT - 1u);
    fw_ticks(WARMUP_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT((gg_conc_t)CONFIG_AL2_DEFAULT - 1, firmware_concentration(&fw));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
}

/* @verifies REQ-ALM-007 REQ-ALM-002 */
static void test_firmware_gas_rising_to_al2_during_the_extension_ends_it(void)
{
    /* False negative guarded: a leak that grows during the extension is not hidden
     * until its end; at AL2 the warm-up ends and ALARM_2 follows. */
    warmup_on_gas(ALARM_1_RAW);
    fw_tick(false, false);
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    set_gas_level(ALARM_2_RAW);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
}

/* @verifies REQ-ALM-007 */
static void test_firmware_warmup_extension_follows_the_stored_thresholds(void)
{
    /* AL1 set to 15.0 %LEL: 12.0 %LEL is below it (no extension), 16.0 %LEL is above. */
    config_t cfg;

    TEST_ASSERT_EQUAL_INT(GG_OK, config_defaults(&cfg));
    cfg.al1 = 150;
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    boot_defaults();
    set_gas_level(120u);
    fw_ticks(WARMUP_TICKS + 1u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));

    hal_eeprom_fake_reset();
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    boot_defaults();
    set_gas_level(160u);
    fw_ticks(WARMUP_TICKS + 1u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
}

/* @verifies REQ-ALM-007 REQ-SAF-011 */
static void test_firmware_start_count_clear_waits_for_the_extended_warmup(void)
{
    /* Two short starts, then a start whose warm-up is extended to 180 s: the
     * counter is cleared 60 s after the real end (240 s), not after 180 s. */
    short_starts(FIRMWARE_SHORT_STARTS_MAX - 1u);
    warmup_on_gas(COLD_SENSOR_LEVEL);
    fw_tick(false, false);
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, START_CLEAR_MS + FIRMWARE_WARMUP_EXTRA_MS - 1u));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));

    hal_eeprom_fake_reset();
    short_starts(FIRMWARE_SHORT_STARTS_MAX - 1u);
    warmup_on_gas(COLD_SENSOR_LEVEL);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, START_CLEAR_MS + FIRMWARE_WARMUP_EXTRA_MS));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-ALM-007 REQ-SAF-002 */
static void test_firmware_no_valid_channel_at_warmup_end_is_a_fault_not_an_extension(void)
{
    /* Both sensors go open circuit on the last sample of the warm-up, after a cold
     * reading between AL1 and AL2: no extension, the FAULT is not delayed. */
    warmup_on_gas(COLD_SENSOR_LEVEL);
    set_gas_raw(0u);
    fw_tick(false, false);
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, fw.det.state_before_fault);
}

/* @verifies REQ-ALM-007 REQ-SAF-002 */
static void test_firmware_channel_fault_during_the_extension_ends_it_and_faults(void)
{
    /* Both sensors go open circuit during the extension: it ends at once, the
     * detector enters FAULT, and the warm-up is over (a FAULT that clears goes
     * back to NORMAL, never to a second warm-up). */
    warmup_on_gas(COLD_SENSOR_LEVEL);
    fw_tick(false, false);
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    set_gas_raw(0u);
    fw_ticks(DIAG_RANGE_SAMPLES, false, false);
    TEST_ASSERT_FALSE(firmware_warmup_extended(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, fw.det.state_before_fault);
}

/**
 * @brief Run a start whose extension ends early on clean air.
 * @return Time of the sample that ended the warm-up.
 */
static uint32_t start_with_early_end(void)
{
    uint32_t end_ms = 0u;
    uint32_t i;

    warmup_on_gas(COLD_SENSOR_LEVEL);
    fw_tick(false, false);
    TEST_ASSERT_TRUE(firmware_warmup_extended(&fw));
    set_gas_raw(CLEAN_RAW);
    for (i = 0u; (i < FILTER_SETTLE_TICKS) && (end_ms == 0u); i++) {
        fw_tick(false, false);
        if (firmware_state(&fw) == DET_STATE_NORMAL) {
            end_ms = now_test - TICK_MS;
        }
    }
    TEST_ASSERT_TRUE(end_ms > 0u);
    return end_ms;
}

/* @verifies REQ-ALM-007 REQ-SAF-011 */
static void test_firmware_start_count_clear_follows_an_early_end_of_the_extension(void)
{
    /* The extension ends a few samples after 120 s: the counter is cleared 60 s
     * after that real end, well before the 240 s of a full extension. */
    uint32_t end_ms;

    short_starts(FIRMWARE_SHORT_STARTS_MAX - 1u);
    end_ms = start_with_early_end();
    TEST_ASSERT_TRUE(end_ms < (START_CLEAR_MS + FIRMWARE_WARMUP_EXTRA_MS));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, end_ms + FIRMWARE_STABLE_RUN_MS - 1u));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));

    hal_eeprom_fake_reset();
    short_starts(FIRMWARE_SHORT_STARTS_MAX - 1u);
    end_ms = start_with_early_end();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, end_ms + FIRMWARE_STABLE_RUN_MS));
    short_start();
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_is_not_measured_before_two_seconds(void)
{
    /* The supply may dip for a moment when it is plugged: the first measurement waits 2 s. */
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, 0u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS - 1u));
    TEST_ASSERT_EQUAL_UINT8(0u, count_bandgap_entries());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_UINT8(1u, count_bandgap_entries());
}

/* @verifies REQ-SAF-004 */
static void test_firmware_single_bad_bandgap_is_logged_but_raises_no_fault(void)
{
    /* The power-up dip seen on the bench: one bad measurement, a good one 1 s later.
     * It is logged (diagnosis) but it is no ADC fault. An isolated bad measurement
     * later on is no fault either, and is not logged again. */
    uint32_t later_ms = FIRMWARE_BANDGAP_FIRST_MS;

    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(266u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(DIAG_BANDGAP_NOMINAL));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_bandgap_entries());

    later_ms += FIRMWARE_BANDGAP_CONFIRM_MS;
    later_ms += FIRMWARE_BANDGAP_PERIOD_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, later_ms));
    later_ms += FIRMWARE_BANDGAP_CONFIRM_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(DIAG_BANDGAP_NOMINAL));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, later_ms));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_bandgap_entries());
}

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_confirmation_comes_one_second_later_not_before(void)
{
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS - 1u));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-004 */
static void test_firmware_failed_bandgap_read_then_out_of_tolerance_is_a_fault(void)
{
    /* A failed read and an out-of-tolerance value both count as bad: two in a row are the fault. */
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    hal_adc_fake_fail_bandgap(true);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    hal_adc_fake_fail_bandgap(false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(300u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/* @verifies REQ-SAF-004 */
static void test_firmware_out_of_tolerance_then_failed_bandgap_read_is_a_fault(void)
{
    /* The other order: an out-of-tolerance value, then a failed read 1 s later. */
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    hal_adc_fake_fail_bandgap(true);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, FIRMWARE_BANDGAP_FIRST_MS + FIRMWARE_BANDGAP_CONFIRM_MS));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
}

/** @brief Start time 2.5 s before the millisecond counter wraps: the first measurement comes before the wrap, its confirmation after. */
#define BANDGAP_WRAP_START_MS 0xFFFFF63Cu

/* @verifies REQ-SAF-004 */
static void test_firmware_bandgap_timing_holds_across_the_timer_wrap(void)
{
    /* A start just before the 32-bit counter wraps: the 2 s and 1 s waits still hold. */
    uint32_t at_ms = BANDGAP_WRAP_START_MS;

    TEST_ASSERT_EQUAL_INT(GG_OK, hal_stack_paint());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_boot(&fw, HAL_RESET_POWER_ON, BANDGAP_WRAP_START_MS));
    set_gas_raw(CLEAN_RAW);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_bandgap(150u));
    at_ms += FIRMWARE_BANDGAP_FIRST_MS;
    at_ms -= 1u;
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    TEST_ASSERT_EQUAL_UINT8(0u, count_bandgap_entries());
    at_ms += 1u;
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    TEST_ASSERT_EQUAL_UINT8(1u, count_bandgap_entries());
    /* 100 ms later, still before the wrap: a sum that wraps (from + wait) would call it due. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms + TICK_MS));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, at_ms + TICK_MS));
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    /* The confirmation falls after the wrap: 999 ms is too early, 1000 ms is the fault. */
    at_ms += FIRMWARE_BANDGAP_CONFIRM_MS;
    at_ms -= 1u;
    TEST_ASSERT_TRUE(at_ms < BANDGAP_WRAP_START_MS);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, at_ms));
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    at_ms += 1u;
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, at_ms));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, at_ms));
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_INPUT, fault_code_now());
}

/** @brief Potentiometer at its left end stop on the bench, with its two 330 ohm resistors (docs/07-hardware.md). */
#define SIM_POT_LEFT_RAW 36u
/** @brief Potentiometer at its right end stop on the bench, with its two 330 ohm resistors. */
#define SIM_POT_RIGHT_RAW 986u
/** @brief Lowest reading accepted at the right end stop: 100.0 %LEL. */
#define SIM_POT_RIGHT_MIN 1000
/** @brief Highest reading accepted at the right end stop: 100 %LEL plus one raw step (about 0.1 %LEL). */
#define SIM_POT_RIGHT_MAX 1012

/* @verifies REQ-FUN-003 */
static void test_firmware_sim_potentiometer_end_stops_read_0_and_100_percent(void)
{
#ifndef GG_SIM_POT
    TEST_IGNORE_MESSAGE("simulation build only: the potentiometer replaces the MQ-5");
#else
    /* Bench comfort: the left end stop reads 0 %LEL (clean air), the right one
     * 100 %LEL. Both stay inside the valid range, so no channel fault. */
    gg_conc_t conc;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, CLEAN_RAW));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, SIM_POT_LEFT_RAW));
    fw_ticks(20u, false, false);
    TEST_ASSERT_EQUAL_INT(0, firmware_concentration(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, SIM_POT_RIGHT_RAW));
    fw_ticks(20u, false, false);
    conc = firmware_concentration(&fw);
    TEST_ASSERT_GREATER_OR_EQUAL_INT16(SIM_POT_RIGHT_MIN, conc);
    TEST_ASSERT_LESS_OR_EQUAL_INT16(SIM_POT_RIGHT_MAX, conc);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CHANNEL_FAULT, ANY_ARG));
#endif
}

/** @brief Steps of the main loop for the filtered reading to settle on a new level. */
#define HYST_SETTLE_TICKS 30u

/* @verifies REQ-ALM-005 REQ-CFG-003 */
static void test_firmware_alarm_1_clears_with_the_hysteresis_of_the_configuration(void)
{
    /* Default AL1 10 %LEL and hysteresis 2 %LEL: ALARM_1 holds at 8.0 %LEL and
     * clears below it. The MQ-2 alone carries the gas, so the level is exact.
     * Each level is held for HYST_SETTLE_TICKS: the moving average then reads it. */
    uint32_t clear_level = (uint32_t)CONFIG_AL1_DEFAULT;
    uint32_t below_level;

    clear_level -= (uint32_t)CONFIG_HYSTERESIS_DEFAULT;
    below_level = clear_level - 1u;
    boot_and_reach_normal();
    set_mq2_level_only(ALARM_1_RAW);
    fw_ticks(HYST_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    set_mq2_level_only((uint16_t)clear_level);
    fw_ticks(HYST_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT((gg_conc_t)clear_level, firmware_concentration(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    set_mq2_level_only((uint16_t)below_level);
    fw_ticks(HYST_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
}

/** @brief Read the two bytes of the start counter: the count and its complement. */
static void read_start_count(uint8_t *count, uint8_t *check)
{
    uint8_t bytes[2] = { 0u, 0u };

    TEST_ASSERT_EQUAL_INT(GG_OK, hal_eeprom_read(FIRMWARE_ADDR_START_COUNT, bytes, 2u));
    *count = bytes[0];
    *check = bytes[1];
}

/* @verifies REQ-ALM-006 REQ-SAF-011 */
static void test_firmware_warmup_and_start_count_clear_hold_across_the_timer_wrap(void)
{
    /* A start 2.5 s before the 32-bit counter wraps: the warm-up still lasts 120 s,
     * and the start counter is cleared 60 s after it, stored with its complement. */
    uint8_t count = 0u;
    uint8_t check = 0u;
    uint32_t clear_at;

    (void)memset(&fw, FW_GARBAGE, sizeof(fw));
    now_test = BANDGAP_WRAP_START_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_stack_paint());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_boot(&fw, HAL_RESET_POWER_ON, now_test));
    set_gas_raw(CLEAN_RAW);
    fw_ticks(WARMUP_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));

    clear_at = BANDGAP_WRAP_START_MS;
    clear_at += START_CLEAR_MS;
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, clear_at - 1u));
    read_start_count(&count, &check);
    TEST_ASSERT_EQUAL_UINT8(1u, count);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_health(&fw, clear_at));
    read_start_count(&count, &check);
    TEST_ASSERT_EQUAL_UINT8(0u, count);
    TEST_ASSERT_EQUAL_UINT8(0xFFu, check);
}

/* @verifies REQ-SAF-002 REQ-SAF-007 */
static void test_firmware_reading_at_the_open_circuit_limit_is_never_used(void)
{
    /* DIAG_OPEN_MAX is still the open-circuit rail: with both channels there, no
     * channel is valid, so the FAULT comes at the first sample, not after the
     * DIAG_RANGE_SAMPLES of the range diagnostic. */
    boot_and_reach_normal();
    set_gas_raw(DIAG_OPEN_MAX);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_INPUT, fault_code_now());
}

/* @verifies REQ-HMI-006 */
static void test_firmware_functional_test_ends_exactly_six_seconds_after_it_starts(void)
{
    uint32_t guard = 0u;
    uint32_t started_ms;

    boot_and_reach_normal();
    while (!firmware_test_running(&fw) && (guard < HOLD_LONG_TICKS)) {
        fw_tick(true, false);
        guard++;
    }
    TEST_ASSERT_TRUE(firmware_test_running(&fw));
    started_ms = now_test - TICK_MS;   /* The step that took the long press. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_inputs(&fw, started_ms + HMI_TEST_TOTAL_MS - 1u, false, false));
    TEST_ASSERT_TRUE(firmware_test_running(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_inputs(&fw, started_ms + HMI_TEST_TOTAL_MS, false, false));
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
}

/* @verifies REQ-LOG-001 REQ-SAF-001 */
static void test_firmware_high_maintenance_peak_changes_nothing_but_its_log_entry(void)
{
    /* A gas test above 25.6 %LEL on the MQ-5: its peak needs the high byte of a
     * 16-bit value. Queuing it at the end of MAINTENANCE must touch only the peak
     * copy: no functional test starts, and the relay stays energised. */
    uint32_t i;

    boot_and_reach_normal();
    maintenance_with_gas(MQ5_ALARM_2_RAW, CLEAN_RAW);
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
    for (i = 0u; i < 60u; i++) {
        fw_tick(false, false);
        TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_RELAY));
    }
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_MAINT_PEAK, peak_arg(FIRMWARE_CHANNEL_MQ5, (uint16_t)mq5_level_of(MQ5_ALARM_2_RAW))));
}

/* @verifies REQ-LOG-005 */
static void test_firmware_status_before_the_first_sample_reports_zeros(void)
{
    cli_status_t snap;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DET_STATE_WARMUP, snap.state);
    TEST_ASSERT_EQUAL_INT(0, snap.conc);
    TEST_ASSERT_EQUAL_UINT16(0u, snap.raw_mq5);
    TEST_ASSERT_EQUAL_UINT16(0u, snap.raw_mq2);
    TEST_ASSERT_EQUAL_UINT16(0u, snap.raw_temp);
    TEST_ASSERT_FALSE(snap.temp_valid);
}

/* @verifies REQ-LOG-005 */
static void test_firmware_status_reports_the_concentration_and_zero_for_a_failed_read(void)
{
    cli_status_t snap;

    boot_and_reach_normal();
    set_mq2_level_only(ALARM_1_RAW);
    fw_ticks(HYST_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_status(&fw, &snap));
    TEST_ASSERT_EQUAL_INT((gg_conc_t)ALARM_1_RAW, snap.conc);
    TEST_ASSERT_EQUAL_UINT16(0u, snap.raw_mq5);
}

/* @verifies REQ-NFR-002 */
static void test_firmware_getters_give_the_safe_value_for_null(void)
{
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(NULL));
    TEST_ASSERT_EQUAL_INT(0, firmware_concentration(NULL));
    TEST_ASSERT_FALSE(firmware_warmup_extended(NULL));
    TEST_ASSERT_FALSE(firmware_test_running(NULL));
}

/* @verifies REQ-LOG-006 REQ-CFG-002 */
static void test_firmware_config_reports_the_defaults_and_their_source(void)
{
    cli_config_t out = { .al1 = 1, .al2 = 1, .hysteresis = 1, .warmup_s = 1u, .zero_mq5 = 1u, .zero_mq2 = 1u, .source = 9u };

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_INT(CONFIG_AL1_DEFAULT, out.al1);
    TEST_ASSERT_EQUAL_INT(CONFIG_AL2_DEFAULT, out.al2);
    TEST_ASSERT_EQUAL_INT(CONFIG_HYSTERESIS_DEFAULT, out.hysteresis);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_WARMUP_DEFAULT_S, out.warmup_s);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ2_DEFAULT, out.zero_mq2);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CONFIG_SRC_DEFAULTS, out.source);
}

/* @verifies REQ-LOG-006 REQ-CFG-002 */
static void test_firmware_config_reports_the_stored_values_and_the_copy_used(void)
{
    config_t cfg;
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };
    uint8_t byte = 0u;

    TEST_ASSERT_EQUAL_INT(GG_OK, config_defaults(&cfg));
    cfg.al1 = 150;
    cfg.al2 = 300;
    cfg.hysteresis = 30;
    cfg.warmup_s = 60u;
    cfg.zero_raw[CONFIG_CH_MQ5] = 130u;
    cfg.zero_raw[CONFIG_CH_MQ2] = 50u;
    TEST_ASSERT_EQUAL_INT(GG_OK, config_store(&cfg));
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_INT(150, out.al1);
    TEST_ASSERT_EQUAL_INT(300, out.al2);
    TEST_ASSERT_EQUAL_INT(30, out.hysteresis);
    TEST_ASSERT_EQUAL_UINT16(60u, out.warmup_s);
    TEST_ASSERT_EQUAL_UINT16(130u, out.zero_mq5);
    TEST_ASSERT_EQUAL_UINT16(50u, out.zero_mq2);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CONFIG_SRC_COPY_A, out.source);

    /* Copy A damaged: the same values, from copy B. */
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_eeprom_read(CONFIG_ADDR_A, &byte, 1u));
    byte = (uint8_t)(byte ^ 0x01u);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_eeprom_write(CONFIG_ADDR_A, &byte, 1u));
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_INT(150, out.al1);
    TEST_ASSERT_EQUAL_UINT16(130u, out.zero_mq5);
    TEST_ASSERT_EQUAL_UINT16(50u, out.zero_mq2);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CONFIG_SRC_COPY_B, out.source);
}

/* @verifies REQ-LOG-006 REQ-NFR-002 */
static void test_firmware_config_rejects_null(void)
{
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 0u };

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_config(NULL, &out));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_config(&fw, NULL));
}

/* --- Zero offset out of date (REQ-FUN-007, REQ-HMI-011) --- */

/** @brief Raw value lsb under a zero offset (6 is more than the 5 LSB margin, 5 is not). */
static uint16_t zero_minus(uint16_t zero, uint16_t lsb)
{
    uint16_t value = zero;

    value -= lsb;
    return value;
}
/** @brief Samples in one hour at 100 ms. */
#define HOUR_TICKS 36000u
/** @brief Samples in one minute at 100 ms. */
#define MINUTE_TICKS 600u

/** @brief Set the raw value of each gas channel. */
static void set_raw_each(uint16_t mq5, uint16_t mq2)
{
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ5, mq5));
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_set_value(FIRMWARE_ADC_MQ2, mq2));
}

/** @brief Argument of the first ZERO_LOW entry of a channel; UINT32_MAX when there is none. */
static uint32_t zero_low_arg_of(uint8_t ch)
{
    eventlog_entry_t entry;
    uint8_t slot;
    uint32_t arg = UINT32_MAX;

    for (slot = 0u; (slot < EVENTLOG_ENTRIES) && (arg == UINT32_MAX); slot++) {
        if ((eventlog_read_slot(slot, &entry) == GG_OK) && (entry.code == EVENTLOG_ZERO_LOW)
            && (((uint32_t)entry.arg >> EVENTLOG_PEAK_CHANNEL_SHIFT) == ch)) {
            arg = entry.arg;
        }
    }
    return arg;
}

/** @brief Run until the first ZERO_LOW is logged, at most max_ticks; returns the ticks run. */
static uint32_t ticks_until_zero_low(uint32_t max_ticks)
{
    uint32_t n = 0u;

    while ((n < max_ticks) && (count_entries(EVENTLOG_ZERO_LOW, ANY_ARG) == 0u)) {
        fw_tick(false, false);
        n++;
    }
    return n;
}

/* @verifies REQ-FUN-007 */
static void test_firmware_mq5_under_its_zero_for_one_hour_logs_zero_low_once(void)
{
    uint32_t arg;

    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    /* Warm-up, then 1 h less 1 s under the zero: nothing yet. */
    fw_ticks(WARMUP_TICKS + HOUR_TICKS - 10u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    fw_ticks(20u, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    /* Stamped at the end of the hour: 120 s of warm-up plus 3600 s, within the second (REQ-LOG-002). */
    TEST_ASSERT_UINT32_WITHIN(1u, 3721u, uptime_of(EVENTLOG_ZERO_LOW));
    arg = zero_low_arg_of(FIRMWARE_CHANNEL_MQ5);
    TEST_ASSERT_EQUAL_UINT32(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), arg & EVENTLOG_PEAK_VALUE_MASK);
    /* Another hour under the zero: still one entry (once per channel per boot). */
    fw_ticks(HOUR_TICKS + MINUTE_TICKS, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    assert_uptimes_not_after(now_test);
}

/* @verifies REQ-FUN-007 */
static void test_firmware_mq2_under_its_zero_logs_zero_low_with_its_channel(void)
{
    uint32_t arg;
    uint32_t expected = FIRMWARE_CHANNEL_MQ2;

    boot_defaults();
    set_raw_each(CONFIG_ZERO_MQ5_DEFAULT, zero_minus(CONFIG_ZERO_MQ2_DEFAULT, 6u));
    fw_ticks(WARMUP_TICKS + HOUR_TICKS + 10u, false, false);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, zero_low_arg_of(FIRMWARE_CHANNEL_MQ5));
    arg = zero_low_arg_of(FIRMWARE_CHANNEL_MQ2);
    expected <<= EVENTLOG_PEAK_CHANNEL_SHIFT;
    expected |= zero_minus(CONFIG_ZERO_MQ2_DEFAULT, 6u);
    TEST_ASSERT_EQUAL_UINT32(expected, arg);
}

/* @verifies REQ-FUN-007 */
static void test_firmware_five_lsb_under_the_zero_logs_nothing(void)
{
    /* Limit: 5 LSB under both zeros for two hours is not "more than 5". */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 5u), zero_minus(CONFIG_ZERO_MQ2_DEFAULT, 5u));
    fw_ticks(WARMUP_TICKS + (2u * HOUR_TICKS), false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    TEST_ASSERT_FALSE(firmware_recal(&fw));
}

/* @verifies REQ-FUN-007 */
static void test_firmware_zero_low_hour_starts_after_the_warm_up(void)
{
    /* Under the zero from the start: the warm-up does not count, the hour starts at its end. */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(HOUR_TICKS + 10u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    fw_ticks(WARMUP_TICKS, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
}

/* @verifies REQ-FUN-007 REQ-SAF-002 */
static void test_firmware_open_channel_never_logs_zero_low(void)
{
    /* False positive: an open MQ-5 reads near 0, under its zero, but it is a channel
     * fault, not clean air below the zero. The MQ-2 stays valid at its zero. */
    boot_defaults();
    set_raw_each(3u, CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(WARMUP_TICKS + (2u * HOUR_TICKS), false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CHANNEL_FAULT, (uint16_t)FIRMWARE_CHANNEL_MQ5));
}

/* @verifies REQ-FUN-007 REQ-SAF-003 */
static void test_firmware_stuck_channel_under_its_zero_still_logs_zero_low(void)
{
    /* A frozen value in calm air is left out of the detection (stuck), but it is a
     * real reading: under the zero for an hour, it still reports (ADR-9). */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(WARMUP_TICKS + HOUR_TICKS + 10u, false, false);
    TEST_ASSERT_TRUE(count_entries(EVENTLOG_CHANNEL_FAULT, (uint16_t)FIRMWARE_CHANNEL_MQ5) >= 1u);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
}

/* @verifies REQ-FUN-007 REQ-SAF-008 */
static void test_firmware_both_channels_log_zero_low_in_two_samples_not_one(void)
{
    /* Both channels reach their hour in the same sample: one entry per sample, so the
     * EEPROM time of a sample does not grow by two entries (FMEA F47). */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), zero_minus(CONFIG_ZERO_MQ2_DEFAULT, 6u));
    TEST_ASSERT_TRUE(ticks_until_zero_low(WARMUP_TICKS + HOUR_TICKS + 100u) < (WARMUP_TICKS + HOUR_TICKS + 100u));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_UINT8(2u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    TEST_ASSERT_NOT_EQUAL(UINT32_MAX, zero_low_arg_of(FIRMWARE_CHANNEL_MQ5));
    TEST_ASSERT_NOT_EQUAL(UINT32_MAX, zero_low_arg_of(FIRMWARE_CHANNEL_MQ2));
}

/* @verifies REQ-FUN-007 REQ-HMI-011 */
static void test_firmware_recal_is_set_by_zero_low_and_cleared_by_a_new_boot(void)
{
    boot_defaults();
    TEST_ASSERT_FALSE(firmware_recal(&fw));
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(WARMUP_TICKS + HOUR_TICKS - 10u, false, false);
    TEST_ASSERT_FALSE(firmware_recal(&fw));
    fw_ticks(20u, false, false);
    TEST_ASSERT_TRUE(firmware_recal(&fw));
    /* Not stored: a new boot clears it until the hour is seen again (REQ-HMI-011). */
    boot_defaults();
    TEST_ASSERT_FALSE(firmware_recal(&fw));
    TEST_ASSERT_FALSE(firmware_recal(NULL));
}

/* @verifies REQ-FUN-007 REQ-HMI-011 */
static void test_firmware_zero_low_changes_neither_the_state_nor_the_relay(void)
{
    uint32_t i;
    bool relay_before = false;
    bool relay_after = false;

    /* The values move by 2 LSB every sample, so no channel is stuck and the
     * detector stays in NORMAL; the hour under the zero only warns. */
    boot_defaults();
    for (i = 0u; i < (WARMUP_TICKS + HOUR_TICKS - 10u); i++) {
        uint16_t jitter = (uint16_t)((i % 2u) * 2u);
        uint16_t mq5 = zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 8u);
        uint16_t mq2 = CONFIG_ZERO_MQ2_DEFAULT;

        mq5 += jitter;
        mq2 += jitter;
        set_raw_each(mq5, mq2);
        fw_tick(false, false);
    }
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &relay_before));
    for (i = 0u; i < 20u; i++) {
        uint16_t jitter = (uint16_t)((i % 2u) * 2u);
        uint16_t mq5 = zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 8u);
        uint16_t mq2 = CONFIG_ZERO_MQ2_DEFAULT;

        mq5 += jitter;
        mq2 += jitter;
        set_raw_each(mq5, mq2);
        fw_tick(false, false);
    }
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    TEST_ASSERT_TRUE(firmware_recal(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_relay_energised(&fw, &relay_after));
    TEST_ASSERT_TRUE(relay_before);
    TEST_ASSERT_TRUE(relay_after);
}

/* @verifies REQ-FUN-007 REQ-SAF-005 */
static void test_firmware_a_failed_zero_low_write_does_not_stop_the_sample(void)
{
    /* The record is lost, never the protection: each sample still returns GG_OK
     * (checked in fw_tick), so the watchdog is kicked and the detector keeps running. */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(WARMUP_TICKS + HOUR_TICKS - 10u, false, false);
    hal_eeprom_fake_fail_writes(true);
    fw_ticks(20u, false, false);
    hal_eeprom_fake_fail_writes(false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    TEST_ASSERT_TRUE(firmware_recal(&fw));
    /* Gas after it is still detected. */
    set_raw_each((uint16_t)MQ5_ALARM_2_RAW, CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(30u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_2, firmware_state(&fw));
}

/* @verifies REQ-FUN-007 REQ-SAF-002 */
static void test_firmware_read_error_for_one_sample_restarts_the_zero_low_hour(void)
{
    /* False positive: a failed read is no clean-air data; the hour starts again after it. */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(WARMUP_TICKS + (50u * MINUTE_TICKS), false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, true));
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_adc_fake_fail_channel(FIRMWARE_ADC_MQ5, false));
    fw_ticks(HOUR_TICKS - 10u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    fw_ticks(20u, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
}

/* @verifies REQ-FUN-007 REQ-SAF-002 */
static void test_firmware_channel_in_range_recovery_does_not_count_for_zero_low(void)
{
    /* An open circuit for one second sets a range fault; the in-range readings that
     * follow keep the channel out for 60 s (recovery): they do not count either, so
     * the hour starts when the channel is back in service. */
    boot_defaults();
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(WARMUP_TICKS + (30u * MINUTE_TICKS), false, false);
    set_raw_each(3u, CONFIG_ZERO_MQ2_DEFAULT);
    fw_ticks(10u, false, false);
    /* The open is logged (the frozen value before it may have been logged as stuck too). */
    TEST_ASSERT_TRUE(count_entries(EVENTLOG_CHANNEL_FAULT, (uint16_t)FIRMWARE_CHANNEL_MQ5) >= 1u);
    TEST_ASSERT_FALSE(firmware_recal(&fw));
    set_raw_each(zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 6u), CONFIG_ZERO_MQ2_DEFAULT);
    /* One hour after the open: still in the hour that started after the recovery. */
    fw_ticks(HOUR_TICKS + 10u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    fw_ticks(MINUTE_TICKS + 20u, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
}

/* --- On-board zero calibration (REQ-CAL-001 .. REQ-CAL-005) --- */

/**
 * @brief Steps both inputs are held for the gesture.
 *
 * The debounce takes one step to accept the press and one step to accept the
 * release, so n steps held read as pressed from step 1 to step n: 51 steps
 * held reach 5.0 s on the first released step, 50 steps only 4.9 s.
 */
#define CAL_GESTURE_TICKS 51u
/** @brief Time between two samples in the long calibration runs: the run is timed, not counted. */
#define CAL_SAMPLE_MS 60000u
/** @brief Samples of CAL_SAMPLE_MS from the start to past the end of the 72 h. */
#define CAL_RUN_SAMPLES ((ZEROCAL_RUN_MS / CAL_SAMPLE_MS) + 1u)
/** @brief Samples of CAL_SAMPLE_MS in the 10 min of the decision. */
#define CAL_DECISION_SAMPLES (ZEROCAL_DECISION_MS / CAL_SAMPLE_MS)

/** @brief Phase of the reading of a live sensor: the next value is the base, or the base plus 2. */
static bool s_cal_up;

/** @brief Argument of a CAL entry. */
static uint16_t cal_arg(uint16_t step, uint16_t detail)
{
    uint32_t arg = step;

    arg <<= EVENTLOG_CAL_STEP_SHIFT;
    arg |= detail;
    return (uint16_t)arg;
}

/** @brief Argument of a CAL_ZERO entry. */
static uint16_t cal_zero_arg(uint8_t ch, uint16_t value)
{
    uint32_t arg = ch;

    arg <<= EVENTLOG_PEAK_CHANNEL_SHIFT;
    arg |= value;
    return (uint16_t)arg;
}

/**
 * @brief Set both channels as live sensors around their base: base and base plus 2 in turn.
 *
 * The filter (median of 3, average of 8) then gives base plus 1, and the value
 * never freezes, so the stuck check stays quiet. Pass live false for a frozen value.
 */
static void cal_set(uint16_t mq5, uint16_t mq2, bool live)
{
    uint16_t up = 0u;

    if (live && s_cal_up) {
        up = 2u;
    }
    s_cal_up = !s_cal_up;
    set_raw_each((uint16_t)(mq5 + up), (uint16_t)(mq2 + up));
}

/** @brief n loop steps at 100 ms on live sensors, with the inputs as given. */
static void cal_ticks(uint16_t mq5, uint16_t mq2, uint32_t n, bool button, bool touch)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        cal_set(mq5, mq2, true);
        fw_tick(button, touch);
    }
}

/** @brief n samples, one every CAL_SAMPLE_MS, inputs released. */
static void cal_samples(uint16_t mq5, uint16_t mq2, uint32_t n, bool live)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        cal_set(mq5, mq2, live);
        TEST_ASSERT_EQUAL_INT(GG_OK, firmware_sample(&fw, now_test));
        now_test += CAL_SAMPLE_MS;
    }
}

/** @brief Base readings a little under each default zero: the filtered value is the zero minus 2. */
static uint16_t cal_base(uint16_t zero)
{
    uint32_t base = zero;

    base -= 3u;
    return (uint16_t)base;
}

/** @brief Phase of the calibration now. */
static zerocal_phase_t cal_phase(void)
{
    zerocal_view_t view;

    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_cal_view(&fw, now_test, &view));
    return view.phase;
}

/** @brief Boot, reach NORMAL, settle the filters on live sensors at these bases. */
static void cal_reach_normal(uint16_t mq5, uint16_t mq2)
{
    s_cal_up = false;
    boot_and_reach_normal();
    cal_ticks(mq5, mq2, FILTER_SETTLE_TICKS, false, false);
}

/**
 * @brief Hold both inputs for the gesture, then release them for three steps.
 *
 * The 5 s are reached on the first released step (the debounce still reads them
 * pressed), the calibration starts at the sample of the second, and its START
 * entry is written at the sample of the third.
 */
static void cal_gesture(uint16_t mq5, uint16_t mq2)
{
    cal_ticks(mq5, mq2, CAL_GESTURE_TICKS, true, true);
    cal_ticks(mq5, mq2, 3u, false, false);
}

/** @brief From NORMAL on live sensors: start, run the 72 h, flush the two CAL_ZERO entries. */
static void cal_run_to_the_end(uint16_t mq5, uint16_t mq2)
{
    cal_gesture(mq5, mq2);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, cal_phase());
    cal_samples(mq5, mq2, CAL_RUN_SAMPLES + 2u, true);
}

/* @verifies REQ-CAL-001 REQ-CAL-002 */
static void test_firmware_both_inputs_held_5_s_in_normal_start_a_calibration(void)
{
    zerocal_view_t view;

    cal_reach_normal(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    cal_gesture(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_START, 0u)));
    TEST_ASSERT_UINT32_WITHIN(1u, now_test / FIRMWARE_MS_PER_S, uptime_of(EVENTLOG_CAL));   /* Stamped at the gesture. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_cal_view(&fw, now_test, &view));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, view.phase);
    TEST_ASSERT_EQUAL_UINT8(ZEROCAL_RUN_HOURS, view.hours_left);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, view.old_zero.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ2_DEFAULT, view.old_zero.raw[CONFIG_CH_MQ2]);
    /* Detection goes on: NORMAL, relay energised. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_TRUE(hal_gpio_fake_level(HAL_GPIO_PIN_RELAY));
    assert_uptimes_not_after(now_test);
}

/* @verifies REQ-CAL-001 */
static void test_firmware_gesture_of_4_9_s_starts_nothing_and_5_s_does(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_ticks(mq5, mq2, CAL_GESTURE_TICKS - 1u, true, true);
    cal_ticks(mq5, mq2, 3u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, ANY_ARG));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    cal_gesture(mq5, mq2);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, ANY_ARG));
}

/* @verifies REQ-CAL-001 REQ-HMI-006 REQ-HMI-008 */
static void test_firmware_button_alone_or_touch_alone_never_starts_a_calibration(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_ticks(mq5, mq2, CAL_GESTURE_TICKS + 10u, true, false);   /* 6 s: longer than the gesture. */
    TEST_ASSERT_TRUE(firmware_test_running(&fw));   /* The long press still runs the test, */
    cal_ticks(mq5, mq2, 70u, false, false);
    cal_ticks(mq5, mq2, 2u * CAL_GESTURE_TICKS, false, true);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));   /* the 3 s touch still enters MAINTENANCE, */
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, ANY_ARG));  /* and neither is a calibration. */
}

/* @verifies REQ-CAL-001 */
static void test_firmware_both_inputs_held_start_neither_the_test_nor_maintenance(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_ticks(mq5, mq2, 2u * CAL_GESTURE_TICKS, true, true);   /* 10 s on both. */
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    /* Touch lifted first, the button held 4 s more: still no test. */
    cal_ticks(mq5, mq2, 40u, true, false);
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
    /* Button lifted first this time, the touch held 4 s more: still no MAINTENANCE. */
    cal_ticks(mq5, mq2, 5u, false, false);
    cal_ticks(mq5, mq2, 2u, true, true);
    cal_ticks(mq5, mq2, 40u, false, true);
    cal_ticks(mq5, mq2, 2u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_START, 0u)));
}

/* @verifies REQ-CAL-001 REQ-HMI-008 */
static void test_firmware_stuck_button_leaves_maintenance_to_the_touch(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_ticks(mq5, mq2, 2u * CAL_GESTURE_TICKS, true, false);   /* Button stuck pressed. */
    cal_ticks(mq5, mq2, 2u * CAL_GESTURE_TICKS, true, true);    /* Touch 10 s, 10 s later. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_START, 0u)));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
}

/* @verifies REQ-CAL-002 REQ-SAF-007 */
static void test_firmware_corrupted_calibration_is_an_internal_fault_not_a_reset(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_gesture(mq5, mq2);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, cal_phase());
    (void)memset(&fw.cal.phase, 0x5A, sizeof(fw.cal.phase));   /* A phase no code can write. */
    cal_samples(mq5, mq2, 3u, true);                /* The sample goes on: no watchdog reset. */
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    /* Dropped at once, not cancelled later by the FAULT it causes. */
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_CANCELLED, (uint16_t)DET_STATE_FAULT)));
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_INTERNAL, fault_code_now());
}

/* @verifies REQ-CAL-001 */
static void test_firmware_gesture_outside_normal_starts_nothing(void)
{
    /* WARMUP. */
    boot_defaults();
    set_gas_raw(CLEAN_RAW);
    fw_ticks(2u * CAL_GESTURE_TICKS, true, true);
    fw_ticks(2u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_WARMUP, firmware_state(&fw));
    /* ALARM_1. */
    boot_and_reach_normal();
    set_gas_level(ALARM_1_RAW);
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    fw_ticks(2u * CAL_GESTURE_TICKS, true, true);
    fw_ticks(2u, false, false);
    /* MAINTENANCE. */
    set_gas_raw(CLEAN_RAW);
    fw_ticks(HYST_SETTLE_TICKS, false, false);
    fw_ticks(HOLD_LONG_TICKS, false, true);
    fw_tick(false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    fw_ticks(2u * CAL_GESTURE_TICKS, true, true);
    fw_ticks(2u, false, false);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, ANY_ARG));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
}

/* @verifies REQ-CAL-002 REQ-CAL-004 REQ-CAL-005 REQ-LOG-006 */
static void test_firmware_clean_72_h_and_a_long_press_store_the_new_offsets(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);
    uint16_t new_mq5 = (uint16_t)(mq5 + 1u);
    uint16_t new_mq2 = (uint16_t)(mq2 + 1u);
    zerocal_view_t view;
    config_t stored;
    uint32_t expected;
    config_source_t source = CONFIG_SRC_DEFAULTS;
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };

    cal_reach_normal(mq5, mq2);
    cal_run_to_the_end(mq5, mq2);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL_ZERO, cal_zero_arg(CONFIG_CH_MQ5, new_mq5)));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL_ZERO, cal_zero_arg(CONFIG_CH_MQ2, new_mq2)));
    TEST_ASSERT_EQUAL_UINT8(2u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));   /* One per channel, no more. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_cal_view(&fw, now_test, &view));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, view.phase);
    TEST_ASSERT_EQUAL_UINT16(new_mq5, view.new_zero.raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, view.old_zero.raw[CONFIG_CH_MQ5]);
    /* Nothing stored before the long press. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
    /* Long press: stored, logged, and no functional test. */
    cal_ticks(mq5, mq2, HOLD_LONG_TICKS, true, false);
    cal_ticks(mq5, mq2, 2u, false, false);
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_STORED, 0u)));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    TEST_ASSERT_EQUAL_INT(GG_OK, config_load(&stored, &source));
    TEST_ASSERT_EQUAL_INT(CONFIG_SRC_COPY_A, source);
    TEST_ASSERT_EQUAL_UINT16(new_mq5, stored.zero_raw[CONFIG_CH_MQ5]);
    TEST_ASSERT_EQUAL_UINT16(new_mq2, stored.zero_raw[CONFIG_CH_MQ2]);
    TEST_ASSERT_EQUAL_INT(CONFIG_AL1_DEFAULT, stored.al1);   /* The rest is kept. */
    /* The `cfg` answer and the readings follow the new offsets at once. */
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(new_mq5, out.zero_mq5);
    TEST_ASSERT_EQUAL_UINT16(new_mq2, out.zero_mq2);
    TEST_ASSERT_EQUAL_UINT8(CONFIG_SRC_COPY_A, out.source);   /* Was the defaults before the store. */
    /* The MQ-2 reads with its new offset too. */
    set_raw_each(new_mq5, (uint16_t)(new_mq2 + 50u));
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    expected = 50u;
    expected *= FIRMWARE_GAIN_Q8_MQ2;
    expected /= (uint32_t)CALIB_GAIN_ONE;
    TEST_ASSERT_EQUAL_INT((gg_conc_t)expected, firmware_concentration(&fw));
    set_raw_each((uint16_t)(new_mq5 + 50u), new_mq2);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    expected = 50u;
    expected *= FIRMWARE_GAIN_Q8_MQ5;
    expected /= (uint32_t)CALIB_GAIN_ONE;
    TEST_ASSERT_EQUAL_INT((gg_conc_t)expected, firmware_concentration(&fw));
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    assert_uptimes_not_after(now_test);
}

/* @verifies REQ-CAL-005 */
static void test_firmware_no_long_press_in_10_min_logs_the_timeout_and_keeps_the_offsets(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };

    cal_reach_normal(mq5, mq2);
    cal_run_to_the_end(mq5, mq2);
    /* The decision started 2 samples ago: 7 more stay inside its 10 min, the next one ends it. */
    cal_samples(mq5, mq2, CAL_DECISION_SAMPLES - 3u, true);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, cal_phase());
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_TIMEOUT, 0u)));
    cal_samples(mq5, mq2, 1u, true);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    cal_samples(mq5, mq2, 1u, true);   /* The entry is written at the next sample. */
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_TIMEOUT, 0u)));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ2_DEFAULT, out.zero_mq2);
    /* A long press after it runs the functional test again, and stores nothing. */
    cal_ticks(mq5, mq2, HOLD_LONG_TICKS, true, false);
    TEST_ASSERT_TRUE(firmware_test_running(&fw));
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_STORED, 0u)));
}

/** @brief Check that the calibration was cancelled once, for this reason, and nothing else logged. */
static void expect_cancel(uint16_t reason)
{
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_CANCELLED, reason)));
    TEST_ASSERT_EQUAL_UINT8(2u, count_entries(EVENTLOG_CAL, ANY_ARG));   /* START and this CANCEL only. */
}

/* @verifies REQ-CAL-003 */
static void test_firmware_alarm_1_cancels_the_calibration_and_keeps_the_offsets(void)
{
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };

    cal_reach_normal(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    cal_gesture(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    cal_samples(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT), 60u, true);
    set_mq2_level_only(ALARM_1_RAW);
    fw_ticks(FILTER_SETTLE_TICKS, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_ALARM_1, firmware_state(&fw));
    expect_cancel((uint16_t)DET_STATE_ALARM_1);
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
    /* The gas gone, nothing comes back: no second cancel, no result. */
    cal_samples(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT), CAL_RUN_SAMPLES, true);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));
}

/* @verifies REQ-CAL-003 */
static void test_firmware_latched_fault_cancels_the_calibration(void)
{
    cal_reach_normal(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    cal_gesture(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    set_gas_raw(HAL_ADC_RAW_MAX);   /* Both shorted. */
    fw_ticks(10u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    expect_cancel((uint16_t)DET_STATE_FAULT);
}

/* @verifies REQ-CAL-003 */
static void test_firmware_maintenance_cancels_the_calibration(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_gesture(mq5, mq2);
    cal_ticks(mq5, mq2, HOLD_LONG_TICKS, false, true);
    cal_ticks(mq5, mq2, 1u, false, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_MAINTENANCE, firmware_state(&fw));
    expect_cancel((uint16_t)DET_STATE_MAINTENANCE);
}

/* @verifies REQ-CAL-003 REQ-SAF-002 */
static void test_firmware_open_channel_cancels_the_calibration_with_its_channel(void)
{
    uint16_t detail = EVENTLOG_CAL_BY_CHANNEL;
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_gesture(mq5, mq2);
    detail += CONFIG_CH_MQ2;
    cal_ticks(mq5, 0u, 10u, false, false);   /* MQ-2 open; the MQ-5 keeps the detector in NORMAL. */
    TEST_ASSERT_EQUAL_INT(DET_STATE_NORMAL, firmware_state(&fw));
    expect_cancel(detail);
}

/* @verifies REQ-CAL-003 REQ-SAF-003 */
static void test_firmware_stuck_channels_and_their_fault_do_not_cancel_the_calibration(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    /* Calm air: both values frozen for the 72 h, so both channels are stuck and the
     * detector is in the FAULT that ends by itself. That is the clean air measured (ADR-9). */
    cal_reach_normal(mq5, mq2);
    cal_gesture(mq5, mq2);
    cal_samples(mq5, mq2, CAL_RUN_SAMPLES + 2u, false);
    TEST_ASSERT_EQUAL_INT(DET_STATE_FAULT, firmware_state(&fw));
    TEST_ASSERT_EQUAL_INT(DET_FAULT_STUCK, fault_code_now());
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, ANY_ARG));   /* START only. */
    TEST_ASSERT_EQUAL_UINT8(2u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, cal_phase());
}

/* @verifies REQ-CAL-004 */
static void test_firmware_slow_leak_during_the_calibration_is_refused_and_logged(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t leak = CONFIG_ZERO_MQ2_DEFAULT;   /* 31 above the zero, set below: filtered, 32 above. */
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };

    leak += 31u;
    cal_reach_normal(mq5, leak);
    cal_gesture(mq5, leak);
    cal_samples(mq5, leak, CAL_RUN_SAMPLES - 1u, true);
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));
    /* The end: queued, then written from the next sample, one per sample: the two
     * offsets, then the refusal (FMEA F47). */
    cal_samples(mq5, leak, 1u, true);
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));
    cal_samples(mq5, leak, 1u, true);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));
    cal_samples(mq5, leak, 1u, true);
    TEST_ASSERT_EQUAL_UINT8(2u, count_entries(EVENTLOG_CAL_ZERO, ANY_ARG));
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_REFUSED, CONFIG_CH_MQ2)));
    cal_samples(mq5, leak, 1u, true);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_REFUSED, CONFIG_CH_MQ2)));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL_ZERO, cal_zero_arg(CONFIG_CH_MQ2, (uint16_t)(leak + 1u))));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ2_DEFAULT, out.zero_mq2);
}

/* @verifies REQ-CAL-003 */
static void test_firmware_reset_ends_the_calibration_without_storing(void)
{
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };

    cal_reach_normal(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    cal_run_to_the_end(cal_base(CONFIG_ZERO_MQ5_DEFAULT), cal_base(CONFIG_ZERO_MQ2_DEFAULT));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_DECISION, cal_phase());
    boot_defaults();
    TEST_ASSERT_EQUAL_INT(ZEROCAL_IDLE, cal_phase());
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
}

/* @verifies REQ-CAL-005 REQ-HMI-011 REQ-FUN-007 */
static void test_firmware_accepted_calibration_clears_recal_and_rearms_the_zero_watch(void)
{
    uint16_t mq5 = zero_minus(CONFIG_ZERO_MQ5_DEFAULT, 8u);   /* Filtered: 7 under the zero. */
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_samples(mq5, mq2, 62u, true);   /* More than 1 h under the zero. */
    TEST_ASSERT_TRUE(firmware_recal(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    cal_run_to_the_end(mq5, mq2);
    cal_ticks(mq5, mq2, HOLD_LONG_TICKS, true, false);
    cal_ticks(mq5, mq2, 2u, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_STORED, 0u)));
    TEST_ASSERT_FALSE(firmware_recal(&fw));
    /* Two more hours at the same air: it is the new zero now, no new ZERO_LOW. */
    cal_samples(mq5, mq2, 2u * 60u, true);
    TEST_ASSERT_FALSE(firmware_recal(&fw));
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_ZERO_LOW, ANY_ARG));
    /* Lower air again for an hour, plus the minutes the filter takes to settle: the watch works with the new zero. */
    cal_samples(zero_minus(mq5, 8u), mq2, 70u, true);
    TEST_ASSERT_TRUE(firmware_recal(&fw));
}

/* @verifies REQ-CAL-001 */
static void test_firmware_gesture_during_a_calibration_does_not_restart_it(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);
    zerocal_view_t view;

    cal_reach_normal(mq5, mq2);
    cal_gesture(mq5, mq2);
    cal_samples(mq5, mq2, 10u * 60u, true);   /* 10 h. */
    cal_gesture(mq5, mq2);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, ANY_ARG));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_cal_view(&fw, now_test, &view));
    TEST_ASSERT_EQUAL_UINT8(ZEROCAL_RUN_HOURS - 10u, view.hours_left);
}

/* @verifies REQ-CAL-002 REQ-HMI-006 */
static void test_firmware_long_press_during_the_run_still_runs_the_functional_test(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);

    cal_reach_normal(mq5, mq2);
    cal_gesture(mq5, mq2);
    cal_samples(mq5, mq2, 60u, true);
    cal_ticks(mq5, mq2, HOLD_LONG_TICKS, true, false);
    TEST_ASSERT_TRUE(firmware_test_running(&fw));
    TEST_ASSERT_EQUAL_INT(ZEROCAL_RUNNING, cal_phase());
}

/* @verifies REQ-CAL-005 REQ-CFG-001 */
static void test_firmware_failed_store_is_logged_and_keeps_the_offsets(void)
{
    uint16_t mq5 = cal_base(CONFIG_ZERO_MQ5_DEFAULT);
    uint16_t mq2 = cal_base(CONFIG_ZERO_MQ2_DEFAULT);
    cli_config_t out = { .al1 = 0, .al2 = 0, .hysteresis = 0, .warmup_s = 0u, .zero_mq5 = 0u, .zero_mq2 = 0u, .source = 9u };

    cal_reach_normal(mq5, mq2);
    cal_run_to_the_end(mq5, mq2);
    /* The long press is taken on held step TOUCH_ACCEPT_STEP and the accept at the
     * sample of the next step: the EEPROM fails up to that step, then works again
     * for the log entry, written at the sample after. Every sample still returns
     * GG_OK (fw_tick checks it). */
    hal_eeprom_fake_fail_writes(true);
    cal_ticks(mq5, mq2, TOUCH_ACCEPT_STEP + 2u, true, false);
    hal_eeprom_fake_fail_writes(false);
    cal_ticks(mq5, mq2, HOLD_LONG_TICKS - (TOUCH_ACCEPT_STEP + 2u), true, false);
    cal_ticks(mq5, mq2, 2u, false, false);
    TEST_ASSERT_EQUAL_UINT8(1u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_STORE_FAILED, 0u)));
    TEST_ASSERT_EQUAL_UINT8(0u, count_entries(EVENTLOG_CAL, cal_arg(EVENTLOG_CAL_STORED, 0u)));
    TEST_ASSERT_EQUAL_INT(GG_OK, firmware_config(&fw, &out));
    TEST_ASSERT_EQUAL_UINT16(CONFIG_ZERO_MQ5_DEFAULT, out.zero_mq5);
    TEST_ASSERT_FALSE(firmware_test_running(&fw));
}

/* @verifies REQ-CAL-002 REQ-NFR-002 */
static void test_firmware_cal_view_rejects_null(void)
{
    zerocal_view_t view;

    boot_defaults();
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_cal_view(NULL, 0u, &view));
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, firmware_cal_view(&fw, 0u, NULL));
}

// DEV-03: Unity runner entry point, called by the test harness; MISRA 8.6 does not apply.
// cppcheck-suppress misra-c2012-8.6
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_firmware_boot_logs_the_reset_cause);
    RUN_TEST(test_firmware_boot_logs_when_defaults_are_used);
    RUN_TEST(test_firmware_boot_starts_in_warmup_and_the_output_follows_it);
    RUN_TEST(test_firmware_alarm_1_after_warmup_and_three_samples);
    RUN_TEST(test_firmware_mq5_channel_reads_the_mapped_adc_input);
    RUN_TEST(test_firmware_each_channel_subtracts_its_own_zero);
    RUN_TEST(test_firmware_uses_the_mq5_zero_stored_in_the_configuration);
    RUN_TEST(test_firmware_uses_the_mq2_zero_stored_in_the_configuration);
    RUN_TEST(test_firmware_without_a_stored_configuration_uses_the_default_zeros);
    RUN_TEST(test_firmware_mq5_below_its_zero_reads_zero);
    RUN_TEST(test_firmware_mq5_alone_above_al2_raises_alarm_2);
    RUN_TEST(test_firmware_concentration_is_the_last_sample_for_the_display);
    RUN_TEST(test_firmware_both_channels_short_raise_fault_and_drop_the_relay);
    RUN_TEST(test_firmware_touch_for_three_seconds_enters_maintenance);
    RUN_TEST(test_firmware_touch_shorter_than_three_seconds_is_ignored);
    RUN_TEST(test_firmware_short_press_silences_the_alarm_1_buzzer);
    RUN_TEST(test_firmware_a_new_alarm_1_sounds_after_a_silenced_one);
    RUN_TEST(test_firmware_long_press_in_alarm_2_resets_the_latch_when_gas_is_gone);
    RUN_TEST(test_firmware_long_press_in_normal_runs_the_functional_test);
    RUN_TEST(test_firmware_overrun_is_written_to_the_event_log);
    RUN_TEST(test_firmware_three_overruns_latch_fault);
    RUN_TEST(test_firmware_stack_below_64_bytes_latches_fault);
    RUN_TEST(test_firmware_frozen_channel_is_excluded_after_ten_minutes);
    RUN_TEST(test_firmware_both_channels_stuck_give_a_fault_that_ends_by_itself);
    RUN_TEST(test_firmware_stuck_channel_with_the_other_open_latches_the_fault);
    RUN_TEST(test_firmware_adc_error_during_a_stuck_fault_latches_it);
    RUN_TEST(test_firmware_gas_ending_a_stuck_fault_gives_the_alarm_with_the_usual_confirmation);
    RUN_TEST(test_firmware_stuck_fault_episode_is_logged);
    RUN_TEST(test_firmware_bandgap_out_of_tolerance_raises_fault);
    RUN_TEST(test_firmware_bandgap_out_of_tolerance_logs_its_raw_value_once);
    RUN_TEST(test_firmware_bandgap_within_tolerance_logs_nothing);
    RUN_TEST(test_firmware_failed_bandgap_read_is_logged_as_zero_and_raises_fault);
    RUN_TEST(test_firmware_bandgap_fault_latches_even_when_the_log_write_fails);
    RUN_TEST(test_firmware_bandgap_is_logged_again_after_a_reset);
    RUN_TEST(test_firmware_alarm_2_buzzer_beeps_four_times_a_second_at_the_output_rate);
    RUN_TEST(test_firmware_fourth_short_start_enters_fault_and_logs_it);
    RUN_TEST(test_firmware_later_short_starts_stay_in_fault_and_log_each_start);
    RUN_TEST(test_firmware_sixty_seconds_after_warmup_clear_the_start_count);
    RUN_TEST(test_firmware_reset_loop_fault_clears_after_a_full_run_and_a_new_start);
    RUN_TEST(test_firmware_corrupted_start_count_is_read_as_zero);
    RUN_TEST(test_firmware_start_count_stays_at_its_maximum_in_a_long_loop);
    RUN_TEST(test_firmware_start_count_clear_follows_the_stored_warmup);
    RUN_TEST(test_firmware_start_count_is_cleared_sixty_seconds_after_warmup_not_before);
    RUN_TEST(test_firmware_failed_clear_is_tried_again_at_the_next_check);
    RUN_TEST(test_firmware_start_counter_fits_after_the_log_and_a_write_error_fails_the_boot);
    RUN_TEST(test_firmware_channel_fault_is_logged_once);
    RUN_TEST(test_firmware_missing_display_is_logged);
    RUN_TEST(test_firmware_channel_recovery_is_logged);
    RUN_TEST(test_firmware_null_arguments_are_rejected);
    RUN_TEST(test_firmware_maintenance_end_logs_the_peak_of_each_channel);
    RUN_TEST(test_firmware_each_maintenance_starts_a_new_peak);
    RUN_TEST(test_firmware_no_peak_is_logged_outside_maintenance);
    RUN_TEST(test_firmware_status_reports_the_raw_inputs_and_a_valid_temperature);
    RUN_TEST(test_firmware_temperature_outside_its_range_or_unread_is_invalid);
    RUN_TEST(test_firmware_valid_temperature_does_not_move_the_gas_reading_while_the_coefficient_is_zero);
    RUN_TEST(test_firmware_faulty_temperature_never_holds_back_an_alarm);
    RUN_TEST(test_firmware_unplugged_or_freezing_temperature_is_invalid);
    RUN_TEST(test_firmware_temperature_range_is_zero_to_fifty_degrees);
    RUN_TEST(test_firmware_peaks_are_logged_one_per_sample_after_the_mode_change);
    RUN_TEST(test_firmware_a_failed_peak_write_does_not_stop_the_sample);
    RUN_TEST(test_firmware_watchdog_and_brown_out_resets_are_logged_with_their_cause);
    RUN_TEST(test_firmware_every_reset_cause_is_logged_even_the_unknown_one);
    RUN_TEST(test_firmware_bandgap_is_measured_after_60_s_not_before);
    RUN_TEST(test_firmware_bandgap_at_the_tolerance_edges_raises_no_fault);
    RUN_TEST(test_firmware_touch_of_3_s_is_ignored_and_3_2_s_enters_maintenance);
    RUN_TEST(test_firmware_touch_during_an_alarm_does_not_hide_it);
    RUN_TEST(test_firmware_maintenance_ends_after_ten_minutes_not_before);
    RUN_TEST(test_firmware_touch_held_during_maintenance_does_not_extend_it);
    RUN_TEST(test_firmware_temperature_valid_range_ends_exactly_at_217_and_769);
    RUN_TEST(test_firmware_each_sample_reads_both_gas_channels);
    RUN_TEST(test_firmware_low_stack_during_warmup_is_a_fault);
    RUN_TEST(test_firmware_low_stack_during_maintenance_is_a_fault);
    RUN_TEST(test_firmware_plenty_of_stack_never_faults);
    RUN_TEST(test_firmware_gas_is_shown_during_maintenance_but_not_output);
    RUN_TEST(test_firmware_long_press_in_alarm_1_neither_resets_nor_starts_the_test);
    RUN_TEST(test_firmware_long_press_in_fault_never_energises_the_relay);
    RUN_TEST(test_firmware_short_presses_cannot_keep_alarm_2_quiet_past_60_s);
    RUN_TEST(test_firmware_alarm_2_back_from_a_stuck_fault_gets_a_new_silence);
    RUN_TEST(test_firmware_spike_that_ends_a_stuck_fault_raises_no_alarm);
    RUN_TEST(test_firmware_spike_on_a_channel_coming_back_from_stuck_raises_no_alarm);
    RUN_TEST(test_firmware_spike_right_after_a_rail_reading_raises_no_alarm);
    RUN_TEST(test_firmware_gas_during_range_recovery_is_ignored_then_seen_at_recovery);
    RUN_TEST(test_firmware_spike_right_after_a_read_error_raises_no_alarm);
    RUN_TEST(test_firmware_touch_refused_for_gas_and_still_held_never_enters_maintenance);
    RUN_TEST(test_firmware_touch_right_after_maintenance_keeps_its_peaks);
    RUN_TEST(test_firmware_repeated_read_errors_on_one_channel_are_a_logged_channel_fault);
    RUN_TEST(test_firmware_read_error_fault_recovers_after_sixty_seconds_of_good_reads);
    RUN_TEST(test_firmware_four_read_errors_are_no_channel_fault);
    RUN_TEST(test_firmware_read_errors_on_both_channels_latch_the_fault_at_once);
    RUN_TEST(test_firmware_touch_with_gas_between_the_clear_level_and_al1_is_refused);
    RUN_TEST(test_firmware_gas_above_al1_at_warmup_end_extends_it_by_one_minute);
    RUN_TEST(test_firmware_warmup_extension_ends_as_soon_as_the_gas_falls_below_al1);
    RUN_TEST(test_firmware_warmup_is_not_extended_again_after_an_early_end);
    RUN_TEST(test_firmware_clean_air_at_warmup_end_is_no_extension);
    RUN_TEST(test_firmware_warmup_extension_starts_at_al1_not_below);
    RUN_TEST(test_firmware_gas_at_al2_at_warmup_end_alarms_without_extension);
    RUN_TEST(test_firmware_gas_rising_to_al2_during_the_extension_ends_it);
    RUN_TEST(test_firmware_warmup_extension_follows_the_stored_thresholds);
    RUN_TEST(test_firmware_start_count_clear_waits_for_the_extended_warmup);
    RUN_TEST(test_firmware_no_valid_channel_at_warmup_end_is_a_fault_not_an_extension);
    RUN_TEST(test_firmware_channel_fault_during_the_extension_ends_it_and_faults);
    RUN_TEST(test_firmware_start_count_clear_follows_an_early_end_of_the_extension);
    RUN_TEST(test_firmware_bandgap_is_not_measured_before_two_seconds);
    RUN_TEST(test_firmware_single_bad_bandgap_is_logged_but_raises_no_fault);
    RUN_TEST(test_firmware_bandgap_confirmation_comes_one_second_later_not_before);
    RUN_TEST(test_firmware_failed_bandgap_read_then_out_of_tolerance_is_a_fault);
    RUN_TEST(test_firmware_out_of_tolerance_then_failed_bandgap_read_is_a_fault);
    RUN_TEST(test_firmware_bandgap_timing_holds_across_the_timer_wrap);
    RUN_TEST(test_firmware_sim_potentiometer_end_stops_read_0_and_100_percent);
    RUN_TEST(test_firmware_alarm_1_clears_with_the_hysteresis_of_the_configuration);
    RUN_TEST(test_firmware_warmup_and_start_count_clear_hold_across_the_timer_wrap);
    RUN_TEST(test_firmware_reading_at_the_open_circuit_limit_is_never_used);
    RUN_TEST(test_firmware_functional_test_ends_exactly_six_seconds_after_it_starts);
    RUN_TEST(test_firmware_high_maintenance_peak_changes_nothing_but_its_log_entry);
    RUN_TEST(test_firmware_status_before_the_first_sample_reports_zeros);
    RUN_TEST(test_firmware_status_reports_the_concentration_and_zero_for_a_failed_read);
    RUN_TEST(test_firmware_getters_give_the_safe_value_for_null);
    RUN_TEST(test_firmware_config_reports_the_defaults_and_their_source);
    RUN_TEST(test_firmware_config_reports_the_stored_values_and_the_copy_used);
    RUN_TEST(test_firmware_config_rejects_null);
    RUN_TEST(test_firmware_mq5_under_its_zero_for_one_hour_logs_zero_low_once);
    RUN_TEST(test_firmware_mq2_under_its_zero_logs_zero_low_with_its_channel);
    RUN_TEST(test_firmware_five_lsb_under_the_zero_logs_nothing);
    RUN_TEST(test_firmware_zero_low_hour_starts_after_the_warm_up);
    RUN_TEST(test_firmware_open_channel_never_logs_zero_low);
    RUN_TEST(test_firmware_stuck_channel_under_its_zero_still_logs_zero_low);
    RUN_TEST(test_firmware_both_channels_log_zero_low_in_two_samples_not_one);
    RUN_TEST(test_firmware_recal_is_set_by_zero_low_and_cleared_by_a_new_boot);
    RUN_TEST(test_firmware_zero_low_changes_neither_the_state_nor_the_relay);
    RUN_TEST(test_firmware_a_failed_zero_low_write_does_not_stop_the_sample);
    RUN_TEST(test_firmware_read_error_for_one_sample_restarts_the_zero_low_hour);
    RUN_TEST(test_firmware_channel_in_range_recovery_does_not_count_for_zero_low);
    RUN_TEST(test_firmware_both_inputs_held_5_s_in_normal_start_a_calibration);
    RUN_TEST(test_firmware_gesture_of_4_9_s_starts_nothing_and_5_s_does);
    RUN_TEST(test_firmware_button_alone_or_touch_alone_never_starts_a_calibration);
    RUN_TEST(test_firmware_both_inputs_held_start_neither_the_test_nor_maintenance);
    RUN_TEST(test_firmware_stuck_button_leaves_maintenance_to_the_touch);
    RUN_TEST(test_firmware_corrupted_calibration_is_an_internal_fault_not_a_reset);
    RUN_TEST(test_firmware_gesture_outside_normal_starts_nothing);
    RUN_TEST(test_firmware_clean_72_h_and_a_long_press_store_the_new_offsets);
    RUN_TEST(test_firmware_no_long_press_in_10_min_logs_the_timeout_and_keeps_the_offsets);
    RUN_TEST(test_firmware_alarm_1_cancels_the_calibration_and_keeps_the_offsets);
    RUN_TEST(test_firmware_latched_fault_cancels_the_calibration);
    RUN_TEST(test_firmware_maintenance_cancels_the_calibration);
    RUN_TEST(test_firmware_open_channel_cancels_the_calibration_with_its_channel);
    RUN_TEST(test_firmware_stuck_channels_and_their_fault_do_not_cancel_the_calibration);
    RUN_TEST(test_firmware_slow_leak_during_the_calibration_is_refused_and_logged);
    RUN_TEST(test_firmware_reset_ends_the_calibration_without_storing);
    RUN_TEST(test_firmware_accepted_calibration_clears_recal_and_rearms_the_zero_watch);
    RUN_TEST(test_firmware_gesture_during_a_calibration_does_not_restart_it);
    RUN_TEST(test_firmware_long_press_during_the_run_still_runs_the_functional_test);
    RUN_TEST(test_firmware_failed_store_is_logged_and_keeps_the_offsets);
    RUN_TEST(test_firmware_cal_view_rejects_null);
    return UNITY_END();
}
