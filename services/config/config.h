/**
 * @file config.h
 * @brief Configuration: two EEPROM copies (A and B), each with a CRC-16, and safe defaults.
 *
 * Load takes the first valid copy (A, then B), repairs the other one, and falls
 * back to the compiled-in defaults when neither copy is valid. Store validates
 * the values first, then writes copy A and copy B. The thresholds are in 0.1 %LEL
 * (REQ-ALM-005), the warm-up in seconds (REQ-CFG-004), the zero offsets in raw
 * ADC counts (REQ-FUN-003).
 *
 * @req REQ-CFG-001 REQ-CFG-002 REQ-CFG-003 REQ-CFG-004 REQ-FUN-003
 */
#ifndef CONFIG_H
// DEV-02: include guard, not an unused macro
// cppcheck-suppress misra-c2012-2.5
#define CONFIG_H

#include <stdint.h>

#include "common/gg_types/gg_types.h"

/** @brief Size of one stored copy: six 16-bit fields and a 16-bit CRC (ADR-11). */
#define CONFIG_COPY_SIZE 14u
/** @brief EEPROM address of copy A and of copy B. */
#define CONFIG_ADDR_A 0u
#define CONFIG_ADDR_B CONFIG_COPY_SIZE

/** @brief Compiled-in defaults (REQ-CFG-002, REQ-CFG-004). */
#define CONFIG_AL1_DEFAULT       100
#define CONFIG_AL2_DEFAULT       250
#define CONFIG_HYSTERESIS_DEFAULT 20
#define CONFIG_WARMUP_DEFAULT_S  120u

/** @brief Gas channels with a zero offset, and their index in config_t.zero_raw. */
#define CONFIG_CHANNELS 2u
#define CONFIG_CH_MQ5   0u
#define CONFIG_CH_MQ2   1u

#ifdef GG_SIM_POT
/** @brief Default MQ-5 zero, raw (simulation: the potentiometer left end stop). @req REQ-FUN-003 */
#define CONFIG_ZERO_MQ5_DEFAULT 36u
#elif defined(GG_RECAL_TEST)
/**
 * @brief Default MQ-5 zero, raw, of the RECAL bench image only (`make avr-recal`, test report).
 *
 * 135 is more than 5 LSB above clean air (99 to 125 on the bench up to 2026-12-14), so ZERO_LOW
 * and RECAL come after 1 h (REQ-FUN-007). A calibration in this image is refused when
 * the lowest clean air is under 105, more than 30 raw away (REQ-CAL-004): calibrate in
 * the product image. Used only while no valid configuration is stored. Never left on the board (FMEA F49).
 * @req REQ-FUN-003
 */
#define CONFIG_ZERO_MQ5_DEFAULT 135u
#else
/** @brief Default MQ-5 zero, raw (lowest clean-air value on the bench, 2.5 days). @req REQ-FUN-003 */
#define CONFIG_ZERO_MQ5_DEFAULT 111u
#endif
/** @brief Default MQ-2 zero, raw (lowest clean-air value on the bench, 2.5 days). @req REQ-FUN-003 */
#define CONFIG_ZERO_MQ2_DEFAULT 35u

/** @brief Limits of the stored values (REQ-ALM-005, REQ-CFG-004). */
#define CONFIG_AL2_MAX       600
#define CONFIG_WARMUP_MIN_S  30u
#define CONFIG_WARMUP_MAX_S  600u
/** @brief Highest zero offset accepted per channel, raw: above it, clean air is doubtful (REQ-CAL-004). */
#define CONFIG_ZERO_MQ5_MAX  160u
#define CONFIG_ZERO_MQ2_MAX  80u

/** @brief Thresholds, hysteresis, warm-up and zero offsets as stored in each copy. */
typedef struct {
    int16_t al1;         /**< ALARM_1 threshold, 0.1 %LEL. */
    int16_t al2;         /**< ALARM_2 threshold, 0.1 %LEL. */
    int16_t hysteresis;  /**< Hysteresis, 0.1 %LEL. */
    uint16_t warmup_s;   /**< Warm-up duration, seconds. */
    uint16_t zero_raw[CONFIG_CHANNELS]; /**< Zero offset per channel, raw ADC (CONFIG_CH_MQ5, CONFIG_CH_MQ2). */
} config_t;

/** @brief Where the configuration returned by config_load() came from. */
typedef enum {
    CONFIG_SRC_COPY_A,   /**< Copy A was valid. */
    CONFIG_SRC_COPY_B,   /**< Copy A was invalid, copy B was valid. */
    CONFIG_SRC_DEFAULTS  /**< Neither copy was valid: compiled-in defaults (log this). */
} config_source_t;

/**
 * @brief Fill a configuration with the compiled-in defaults.
 * @param cfg  Receives the defaults. Must not be NULL.
 * @return GG_OK, or GG_ERR_NULL.
 * @req REQ-CFG-004 REQ-FUN-003
 */
gg_status_t config_defaults(config_t *cfg);

/**
 * @brief Check a configuration against the stored-value rules.
 *
 * Rules: 0 < al1 < al2 <= 600, 0 <= hysteresis < al1, 30 <= warmup_s <= 600,
 * MQ-5 zero <= 160, MQ-2 zero <= 80.
 * @param cfg  Configuration to check. Must not be NULL.
 * @return GG_OK, GG_ERR_NULL, or GG_ERR_RANGE if a rule is broken.
 * @req REQ-CFG-003 REQ-ALM-005 REQ-CAL-004
 */
gg_status_t config_validate(const config_t *cfg);

/**
 * @brief Load the configuration from the first valid EEPROM copy.
 *
 * If one copy is invalid and the other is valid, the invalid copy is rewritten
 * from the valid one. If the repair write fails, the configuration is still
 * returned, and the write error is returned.
 *
 * @param cfg         Receives the configuration. Must not be NULL.
 * @param out_source  Receives where it came from. Must not be NULL.
 * @return GG_OK, GG_ERR_NULL, or the EEPROM error of a repair write.
 * @req REQ-CFG-001 REQ-CFG-002 REQ-CFG-003
 */
gg_status_t config_load(config_t *cfg, config_source_t *out_source);

/**
 * @brief Validate a configuration, then write copy A and then copy B.
 * @param cfg  Configuration to store. Must not be NULL.
 * @return GG_OK, GG_ERR_NULL, GG_ERR_RANGE (nothing written), or the EEPROM error.
 * @req REQ-CFG-001 REQ-CFG-003
 */
gg_status_t config_store(const config_t *cfg);

#endif /* CONFIG_H */
