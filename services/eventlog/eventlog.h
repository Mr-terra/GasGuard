/**
 * @file eventlog.h
 * @brief Event log: a ring of 110 entries in EEPROM, written only on events.
 *
 * Each entry holds an uptime timestamp in seconds, an event code, a 16-bit
 * argument and a CRC-16 (REQ-LOG-002). The ring head (the next slot
 * to write) is stored in EEPROM, so the log survives a reset. Entries are
 * written only when an event happens, never periodically (REQ-LOG-003), to
 * limit EEPROM wear.
 *
 * @req REQ-LOG-001 REQ-LOG-002 REQ-LOG-003
 */
#ifndef EVENTLOG_H
// DEV-02: include guard, not an unused macro
// cppcheck-suppress misra-c2012-2.5
#define EVENTLOG_H

#include <stdint.h>

#include "common/gg_types/gg_types.h"

/**
 * @brief Number of entries in the ring (REQ-LOG-001).
 *
 * 110 is the largest ring that fits in the 1 KB EEPROM: 28 bytes of
 * configuration (two copies of 14), 1 byte of head, 110 x 9 bytes of entries
 * and the 2-byte start counter that follows them: the last byte used is 1020,
 * so 1021 of the 1024 bytes are used (ADR-11). firmware.h checks this layout
 * at compile time.
 */
#define EVENTLOG_ENTRIES 110u
/** @brief Bytes per stored entry: 4 timestamp, 1 code, 2 argument, 2 CRC-16. */
#define EVENTLOG_ENTRY_SIZE 9u
/** @brief EEPROM address of the ring head (one byte), and of the first entry. */
#define EVENTLOG_ADDR_HEAD 28u
#define EVENTLOG_ADDR_ENTRIES 29u

/** @brief Event codes (REQ-LOG-001): mode transitions, faults, resets, configuration. */
typedef enum {
    EVENTLOG_MODE_CHANGE = 1,
    EVENTLOG_FAULT = 2,
    EVENTLOG_RESET = 3,
    EVENTLOG_CONFIG = 4,
    EVENTLOG_OVERRUN = 5,  /**< A scheduler cycle took longer than 100 ms (REQ-SAF-008). */
    EVENTLOG_CHANNEL_FAULT = 6,  /**< A gas channel became faulty; arg is the channel index (REQ-SAF-002, REQ-SAF-003). */
    EVENTLOG_DISPLAY_FAULT = 7,  /**< The display did not answer at boot; the detector runs without it (REQ-HMI-001). */
    EVENTLOG_CHANNEL_RECOVERED = 8,  /**< A gas channel is back in service; arg is the channel index (REQ-SAF-002). */
    EVENTLOG_BANDGAP = 9,  /**< First bandgap measurement out of tolerance since boot; arg is the raw value, 0 if the read failed (REQ-SAF-004, REQ-LOG-001). */
    EVENTLOG_MAINT_PEAK = 10,  /**< End of MAINTENANCE: highest reading of one channel during it; arg packs the channel and the peak (REQ-LOG-001). */
    EVENTLOG_ZERO_LOW = 11,  /**< A channel stayed more than 5 LSB under its zero for 1 h; arg packs the channel and the lowest filtered raw value, as a PEAK (REQ-FUN-007). */
    EVENTLOG_CAL = 12,  /**< A step of the zero calibration; arg packs the step and its detail (EVENTLOG_CAL_START ..., REQ-CAL-001 .. REQ-CAL-005). */
    EVENTLOG_CAL_ZERO = 13  /**< Offset measured by a calibration at the end of its 72 h; arg packs the channel and the value, as a PEAK; 4095 means no usable sample in the 72 h (REQ-CAL-004, REQ-CAL-005). */
} eventlog_code_t;

/**
 * @brief Argument of EVENTLOG_MAINT_PEAK: channel index in the top 4 bits, peak in
 * 0.1 %LEL in the low 12 bits (0 .. 4095, well above the 100 %LEL scale end).
 * EVENTLOG_ZERO_LOW packs its channel and its raw value (0 .. 1023) the same way.
 */
#define EVENTLOG_PEAK_CHANNEL_SHIFT 12u
#define EVENTLOG_PEAK_VALUE_MASK 0x0FFFu

/**
 * @brief Argument of EVENTLOG_CAL: the step in the top 4 bits, its detail in the low 12 bits.
 *
 * CANCELLED gives the cause: the detector state that cancelled it, with the
 * values of a MODE entry (2 ALARM_1, 3 ALARM_2, 4 FAULT, 5 MAINTENANCE), or
 * EVENTLOG_CAL_BY_CHANNEL plus the index of an excluded channel. REFUSED gives
 * the first channel that failed a check. The other steps give 0.
 */
#define EVENTLOG_CAL_STEP_SHIFT 12u
#define EVENTLOG_CAL_START 0u         /**< Started by the gesture (REQ-CAL-001). */
#define EVENTLOG_CAL_STORED 1u        /**< Accepted and stored (REQ-CAL-005). */
#define EVENTLOG_CAL_CANCELLED 2u     /**< Cancelled, offsets kept (REQ-CAL-003). */
#define EVENTLOG_CAL_REFUSED 3u       /**< A result outside the guards, offsets kept (REQ-CAL-004). */
#define EVENTLOG_CAL_TIMEOUT 4u       /**< No long press within 10 min, offsets kept (REQ-CAL-005). */
#define EVENTLOG_CAL_STORE_FAILED 5u  /**< Accepted, but the EEPROM write failed: offsets in use kept (REQ-CAL-005). */
/** @brief Detail of a cancel by an excluded channel: this value plus the channel index. */
#define EVENTLOG_CAL_BY_CHANNEL 8u

/** @brief Last valid event code: the log refuses higher codes and the CLI sizes its name table on it. */
#define EVENTLOG_CODE_LAST EVENTLOG_CAL_ZERO

/** @brief One logged event. */
typedef struct {
    uint32_t uptime_s;     /**< Seconds since boot. */
    eventlog_code_t code;  /**< What happened. */
    uint16_t arg;          /**< Event-specific argument (for example the new mode). */
} eventlog_entry_t;

/**
 * @brief Append one event at the ring head, then advance the head.
 *
 * The event is passed as a structure so that its fields cannot be swapped by
 * mistake (the three fields have different roles, not different types).
 *
 * @param entry  Event to store: uptime_s, code (one of eventlog_code_t) and arg. Must not be NULL.
 * @return GG_OK, GG_ERR_NULL, GG_ERR_RANGE for an unknown code, or the EEPROM error.
 * @req REQ-LOG-001 REQ-LOG-002 REQ-LOG-003
 */
gg_status_t eventlog_append(const eventlog_entry_t *entry);

/**
 * @brief Read the entry stored in one slot.
 * @param slot  Slot index, 0 .. EVENTLOG_ENTRIES - 1.
 * @param out   Receives the entry. Must not be NULL.
 * @return GG_OK, GG_ERR_RANGE or GG_ERR_NULL, GG_ERR_CRC if the slot was never
 *         written or its checksum is wrong, or the EEPROM error.
 * @req REQ-LOG-002
 */
gg_status_t eventlog_read_slot(uint8_t slot, eventlog_entry_t *out);

/**
 * @brief Read the ring head: the slot that the next event will use.
 * @param out_head  Receives the head, 0 .. EVENTLOG_ENTRIES - 1. Must not be NULL.
 *                  A stored value out of range is reported as 0.
 * @return GG_OK, GG_ERR_NULL, or the EEPROM error.
 * @req REQ-LOG-001
 */
gg_status_t eventlog_head(uint8_t *out_head);

#endif /* EVENTLOG_H */
