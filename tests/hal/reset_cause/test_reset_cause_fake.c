/* Unit tests for the host reset-cause fake, which stands in for hal/reset_cause/reset_cause.h on the PC. */
#include "unity.h"
#include "common/gg_types/gg_types.h"
#include "hal/reset_cause/reset_cause.h"
#include "hal/reset_cause/reset_cause_fake.h"

#include <stddef.h>
#include <stdint.h>

/* DEV-03: Unity hooks, called by the framework; MISRA 8.6 and unusedFunction do not apply. */
// cppcheck-suppress misra-c2012-8.6
void setUp(void);
// cppcheck-suppress misra-c2012-8.6
void tearDown(void);

void setUp(void)
{
    hal_reset_cause_fake_reset();
}

void tearDown(void) {}

/* @verifies REQ-SAF-006 */
static void test_hal_reset_cause_defaults_to_power_on(void)
{
    TEST_ASSERT_EQUAL_INT(HAL_RESET_POWER_ON, hal_reset_cause_get());
}

/* @verifies REQ-SAF-006 */
static void test_hal_reset_cause_returns_scripted_watchdog(void)
{
    hal_reset_cause_fake_set(HAL_RESET_WATCHDOG);

    TEST_ASSERT_EQUAL_INT(HAL_RESET_WATCHDOG, hal_reset_cause_get());
}

/* @verifies REQ-SAF-006 */
static void test_hal_reset_cause_efuse_defaults_to_the_uno_value_and_follows_the_script(void)
{
    uint8_t efuse = 0u;

    TEST_ASSERT_EQUAL_INT(GG_OK, hal_reset_cause_efuse(&efuse));
    TEST_ASSERT_EQUAL_HEX8(HAL_RESET_CAUSE_FAKE_EFUSE_DEFAULT, efuse);
    hal_reset_cause_fake_set_efuse(0xFCu);
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_reset_cause_efuse(&efuse));
    TEST_ASSERT_EQUAL_HEX8(0xFCu, efuse);
    hal_reset_cause_fake_reset();
    TEST_ASSERT_EQUAL_INT(GG_OK, hal_reset_cause_efuse(&efuse));
    TEST_ASSERT_EQUAL_HEX8(HAL_RESET_CAUSE_FAKE_EFUSE_DEFAULT, efuse);
}

/* @verifies REQ-SAF-006 REQ-NFR-002 */
static void test_hal_reset_cause_efuse_rejects_null(void)
{
    TEST_ASSERT_EQUAL_INT(GG_ERR_NULL, hal_reset_cause_efuse(NULL));
}

// cppcheck-suppress misra-c2012-8.6
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_hal_reset_cause_defaults_to_power_on);
    RUN_TEST(test_hal_reset_cause_returns_scripted_watchdog);
    RUN_TEST(test_hal_reset_cause_efuse_defaults_to_the_uno_value_and_follows_the_script);
    RUN_TEST(test_hal_reset_cause_efuse_rejects_null);
    return UNITY_END();
}
