/**
 * @file reset_cause_avr.c
 * @brief Reads why the MCU last reset, once, at boot.
 *
 * How it works
 * ------------
 * The MCU status register MCUSR keeps one flag per reset source. The first call
 * reads the register, clears it so that the next reset starts from a clean state,
 * and stores the answer. Exactly one flag set gives that cause. No flag or
 * several flags is reported as HAL_RESET_UNKNOWN: the reset cannot be explained,
 * which is treated as suspicious (REQ-SAF-006). Later calls return the stored
 * answer, because the register was already cleared.
 *
 * The extended fuse byte is read with the LPM instruction after setting BLBSET
 * in SPMCSR (avr-libc `boot_lock_fuse_bits_get`). The two must follow each other
 * within three clock cycles, so interrupts are held off for that read. The
 * bootloader cannot read the fuses for avrdude; only the bench image calls it.
 *
 * @req REQ-SAF-006
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <avr/boot.h>
#include <avr/interrupt.h>
#include <avr/io.h>

#include "common/gg_types/gg_types.h"
#include "hal/reset_cause/reset_cause.h"

/**
 * @brief Return the cause of the last reset and clear the status flags.
 * @req REQ-SAF-006
 */
hal_reset_cause_t hal_reset_cause_get(void)
{
    /* Cached result of the first read of MCUSR (the register is cleared by that read). */
    static bool read_done = false;
    static hal_reset_cause_t cached = HAL_RESET_UNKNOWN;
    hal_reset_cause_t cause = HAL_RESET_UNKNOWN;

    if (!read_done) {
        uint8_t flags = MCUSR;
        uint8_t set = 0u;
        MCUSR = 0u;              /* clear the flags so the next reset is clean */

        if ((flags & (uint8_t)(1u << PORF)) != 0u) { set++; cause = HAL_RESET_POWER_ON; }
        if ((flags & (uint8_t)(1u << EXTRF)) != 0u) { set++; cause = HAL_RESET_EXTERNAL; }
        if ((flags & (uint8_t)(1u << BORF)) != 0u) { set++; cause = HAL_RESET_BROWN_OUT; }
        if ((flags & (uint8_t)(1u << WDRF)) != 0u) { set++; cause = HAL_RESET_WATCHDOG; }

        cached = (set == 1u) ? cause : HAL_RESET_UNKNOWN;
        read_done = true;
    }
    return cached;
}

/**
 * @brief Read the extended fuse byte (its BODLEVEL bits set the brown-out level).
 * @req REQ-SAF-006
 */
gg_status_t hal_reset_cause_efuse(uint8_t *efuse)
{
    gg_status_t status = GG_OK;

    if (efuse == NULL) {
        status = GG_ERR_NULL;
    } else {
        uint8_t sreg = SREG;

        cli();   /* SPMCSR write then LPM within 3 cycles: no interrupt in between. */
        *efuse = boot_lock_fuse_bits_get(GET_EXTENDED_FUSE_BITS);
        SREG = sreg;
    }
    return status;
}
