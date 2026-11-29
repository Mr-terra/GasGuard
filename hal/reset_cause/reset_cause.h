/**
 * @file reset_cause.h
 * @brief Hardware interface: why the microcontroller last reset.
 *
 * Read once at boot, then logged and shown on the display (REQ-SAF-006).
 * The extended fuse byte is also readable here: its BODLEVEL bits set the
 * supply level of a brown-out reset (FMEA F13). Only the bench image reads it.
 *
 * @req REQ-SAF-006
 */
#ifndef HAL_RESET_CAUSE_H
// DEV-02: include guard, not an unused macro
// cppcheck-suppress misra-c2012-2.5
#define HAL_RESET_CAUSE_H

#include <stdint.h>

#include "common/gg_types/gg_types.h"

/** @brief Reset source, as reported by the MCU status register. */
typedef enum {
    HAL_RESET_POWER_ON = 0, /**< Power-on reset. */
    HAL_RESET_EXTERNAL,     /**< Reset pin (manual reset or programmer). */
    HAL_RESET_BROWN_OUT,    /**< Supply fell below the BOD level. */
    HAL_RESET_WATCHDOG,     /**< Watchdog timeout: the main loop stalled. */
    HAL_RESET_UNKNOWN       /**< Several flags set or none: treat as suspicious. */
} hal_reset_cause_t;

/**
 * @brief Return the cause of the last reset and clear the status flags.
 *
 * Must be called once, early in boot, before the watchdog is enabled.
 *
 * @return The reset cause.
 * @req REQ-SAF-006
 */
// DEV-04: HAL interface or test control API, one definition on the PC
// cppcheck-suppress misra-c2012-8.7
hal_reset_cause_t hal_reset_cause_get(void);

/**
 * @brief Read the extended fuse byte of the MCU.
 *
 * Bits 2..0 are BODLEVEL: 0b111 brown-out detection off, 0b110 1.8 V,
 * 0b101 2.7 V, 0b100 4.3 V, 0b0xx reserved (ATmega328P datasheet, BODLEVEL fuse
 * coding). The bootloader
 * cannot read the fuses, so the firmware reads them itself (bench image, `#b`).
 * Tagged REQ-SAF-006: the BOD level is the supply level at which the brown-out
 * reset that this requirement reports happens (FMEA F13).
 *
 * @param efuse  Receives the extended fuse byte. Must not be NULL.
 * @return GG_OK or GG_ERR_NULL.
 * @req REQ-SAF-006
 */
// DEV-04: HAL interface or test control API, one definition on the PC
// cppcheck-suppress misra-c2012-8.7
gg_status_t hal_reset_cause_efuse(uint8_t *efuse);

#endif /* HAL_RESET_CAUSE_H */
