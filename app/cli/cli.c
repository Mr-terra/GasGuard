/**
 * @file cli.c
 * @brief Command line: receive a line, run `log`, `status` or `cfg`, print the answer as text.
 *
 * How it works
 * ------------
 * Each received byte is appended to a 16-byte line; a line end runs the
 * command. `log` reads the ring from its head, which is the oldest entry once
 * the ring has wrapped, so the lines come out in time order. Unwritten slots
 * fail their checksum and are skipped. Each line is formatted into a small
 * local buffer by hand (no printf, to keep the flash small) and sent with the
 * transmit function the caller gives. The text is handled as bytes, with the
 * ASCII codes named below. A PEAK, ZERO_LOW, CAL or CAL_ZERO argument packs two
 * values and is printed as two numbers ("<channel> <peak>", "<step> <detail>"),
 * so the operator never decodes it by hand. `status` answers
 * at once from the snapshot the caller keeps up to date; sent during a `log`
 * dump, it may find the transmit buffer full and be lost, so it is sent again.
 * `cfg` answers the same way from the configuration the caller gives: it only
 * reads, nothing can be changed from the PC.
 *
 * @req REQ-LOG-004 REQ-LOG-005 REQ-LOG-006
 */
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "app/cli/cli.h"
#include "common/gg_types/gg_types.h"
#include "services/eventlog/eventlog.h"

/** @brief Largest output line, line end included: CFG 45 bytes, STATUS 38, a log entry 32 (every field at its type maximum). */
#define CLI_OUT_MAX 48u

/** @brief Size of the code name table: the last event code plus one (index 0 is unused). */
#define CLI_CODE_NAMES ((uint8_t)EVENTLOG_CODE_LAST + 1u)

/** @brief Digits of a 32-bit decimal number. */
#define CLI_UINT32_DIGITS 10u

/** @brief ASCII codes used by the command line. */
#define CLI_ASCII_CR    13u    /* '\r' */
#define CLI_ASCII_LF    10u    /* '\n' */
#define CLI_ASCII_SPACE 32u    /* ' ' */
#define CLI_ASCII_ZERO  48u    /* '0' */
#define CLI_ASCII_D     68u    /* 'D' */
#define CLI_ASCII_E     69u    /* 'E' */
#define CLI_ASCII_N     78u    /* 'N' */

/** @brief Output line being built. */
typedef struct {
    uint8_t buf[CLI_OUT_MAX];  /**< Bytes of the line. */
    uint8_t len;               /**< Bytes in use, at most CLI_OUT_MAX. */
} cli_out_t;

/** @brief Append one byte, if there is room. */
static void out_byte(cli_out_t *out, uint8_t c)
{
    if (out->len < CLI_OUT_MAX) {
        out->buf[out->len] = c;
        out->len++;
    }
}

/** @brief Append a zero-terminated text, if there is room. */
static void out_text(cli_out_t *out, const char *text)
{
    uint8_t i = 0u;

    while (text[i] != '\0') {
        out_byte(out, (uint8_t)text[i]);
        i++;
    }
}

/** @brief Append a 32-bit decimal number, most significant digit first. */
static void out_uint32(cli_out_t *out, uint32_t value)
{
    uint8_t digits[CLI_UINT32_DIGITS];
    uint32_t remaining = value;
    uint8_t n = 0u;

    do {
        digits[n] = (uint8_t)(CLI_ASCII_ZERO + (uint8_t)(remaining % 10u));
        n++;
        remaining = remaining / 10u;
    } while ((remaining > 0u) && (n < CLI_UINT32_DIGITS));
    while (n > 0u) {
        n--;
        out_byte(out, digits[n]);
    }
}

/** @brief Send the line built so far, and empty it. */
static gg_status_t out_flush(cli_out_t *out, cli_write_fn write)
{
    gg_status_t status = write(out->buf, out->len);

    out->len = 0u;
    return status;
}

/**
 * @brief Name of an event code, as printed in the log (REQ-LOG-004).
 *
 * A table indexed by the code: one line per code, so a new code adds one line
 * and no branch. A code outside the table, or without a name, prints as UNKNOWN.
 *
 * @param code  Event code read from the log.
 * @return The name, never NULL.
 */
static const char *code_name(eventlog_code_t code)
{
    static const char *const k_names[CLI_CODE_NAMES] = {
        [EVENTLOG_MODE_CHANGE] = "MODE",
        [EVENTLOG_FAULT] = "FAULT",
        [EVENTLOG_RESET] = "RESET",
        [EVENTLOG_CONFIG] = "CONFIG",
        [EVENTLOG_OVERRUN] = "OVERRUN",
        [EVENTLOG_CHANNEL_FAULT] = "CHANNEL",
        [EVENTLOG_DISPLAY_FAULT] = "DISPLAY",
        [EVENTLOG_CHANNEL_RECOVERED] = "RECOVERED",
        [EVENTLOG_BANDGAP] = "BANDGAP",
        [EVENTLOG_MAINT_PEAK] = "PEAK",
        [EVENTLOG_ZERO_LOW] = "ZERO_LOW",
        [EVENTLOG_CAL] = "CAL",
        [EVENTLOG_CAL_ZERO] = "CAL_ZERO",
    };
    const char *name = "UNKNOWN";
    uint8_t index = (uint8_t)code;

    if ((index < CLI_CODE_NAMES) && (k_names[index] != NULL)) {
        name = k_names[index];
    }
    return name;
}

/* CAL packs its step where PEAK packs its channel: one split prints them all. */
#if EVENTLOG_CAL_STEP_SHIFT != EVENTLOG_PEAK_CHANNEL_SHIFT
#error "CAL and PEAK arguments must be packed the same way"
#endif

/**
 * @brief Whether the argument of a code packs two values (REQ-LOG-004).
 * @param code  Event code.
 * @return true for PEAK, ZERO_LOW, CAL and CAL_ZERO.
 * @req REQ-LOG-004
 */
static bool is_packed(eventlog_code_t code)
{
    return (code == EVENTLOG_MAINT_PEAK) || (code == EVENTLOG_ZERO_LOW) || (code == EVENTLOG_CAL)
           || (code == EVENTLOG_CAL_ZERO);
}

/**
 * @brief Print one entry: "<slot> <uptime_s> <code> <arg>" and the line end.
 *
 * A packed argument is printed as two numbers: "<channel> <value>" for PEAK,
 * ZERO_LOW and CAL_ZERO, "<step> <detail>" for CAL, so the operator reads them
 * without decoding.
 */
static gg_status_t print_entry(uint8_t slot, const eventlog_entry_t *entry, cli_write_fn write)
{
    cli_out_t out;

    out.len = 0u;
    out_uint32(&out, slot);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, entry->uptime_s);
    out_byte(&out, CLI_ASCII_SPACE);
    out_text(&out, code_name(entry->code));
    out_byte(&out, CLI_ASCII_SPACE);
    if (is_packed(entry->code)) {
        out_uint32(&out, (uint32_t)entry->arg >> EVENTLOG_PEAK_CHANNEL_SHIFT);
        out_byte(&out, CLI_ASCII_SPACE);
        out_uint32(&out, (uint32_t)entry->arg & EVENTLOG_PEAK_VALUE_MASK);
    } else {
        out_uint32(&out, entry->arg);
    }
    out_byte(&out, CLI_ASCII_CR);
    out_byte(&out, CLI_ASCII_LF);
    return out_flush(&out, write);
}

/** @brief Print the END line that closes a dump. */
static gg_status_t print_end(cli_write_fn write)
{
    cli_out_t end;

    end.len = 0u;
    out_byte(&end, CLI_ASCII_E);
    out_byte(&end, CLI_ASCII_N);
    out_byte(&end, CLI_ASCII_D);
    out_byte(&end, CLI_ASCII_CR);
    out_byte(&end, CLI_ASCII_LF);
    return out_flush(&end, write);
}

/**
 * @brief Take the next slot of the dump: print it, or skip it if it holds no valid entry.
 *
 * The position moves on only when the line went out, so a refused write is
 * retried by the next poll (REQ-LOG-004).
 *
 * @param cli    Parser state, with a dump in progress.
 * @param write  Transmit function.
 * @return GG_OK, or the transmit or event log error.
 */
static gg_status_t dump_next(cli_t *cli, cli_write_fn write)
{
    eventlog_entry_t entry;
    /* The ring is read from its head: head + index wraps once at the end of the ring. */
    uint8_t slot = (uint8_t)(cli->dump_head + cli->dump_index);
    gg_status_t status;

    if (slot >= EVENTLOG_ENTRIES) {
        slot = (uint8_t)(slot - EVENTLOG_ENTRIES);
    }
    status = eventlog_read_slot(slot, &entry);
    if (status == GG_OK) {
        status = print_entry(slot, &entry, write);
        if (status == GG_OK) {
            cli->dump_index++;
        }
    } else {
        /* Never written, or corrupted: not part of the log. Other errors are returned. */
        cli->dump_index++;
        if (status == GG_ERR_CRC) {
            status = GG_OK;
        }
    }
    return status;
}

/** @brief Start a dump: take the ring head now, print from the next poll on. */
static gg_status_t start_dump(cli_t *cli)
{
    gg_status_t status = eventlog_head(&cli->dump_head);

    if (status == GG_OK) {
        cli->dump_index = 0u;
        cli->dumping = true;
    }
    return status;
}

/**
 * @brief Compare the received line with a command word.
 * @param cli   Parser state, with the finished line.
 * @param word  Command word, zero-terminated.
 * @return True when the line is exactly the word, no more, no less.
 * @req REQ-LOG-004 REQ-LOG-005 REQ-LOG-006
 */
static bool line_is(const cli_t *cli, const char *word)
{
    uint8_t i = 0u;
    bool same = true;

    while (same && (word[i] != '\0')) {
        same = (i < cli->len) && (cli->line[i] == (uint8_t)word[i]);
        i++;
    }
    return same && (i == cli->len);
}

/**
 * @brief A signed value as an unsigned number for the text line: a negative one is 0.
 * @param value  Value to print.
 * @return The value, or 0 when it is negative.
 */
static uint32_t non_negative(gg_conc_t value)
{
    uint32_t result = 0u;

    if (value > 0) {
        result = (uint32_t)value;
    }
    return result;
}

/**
 * @brief Print the `status` line: "STATUS <state> <conc> <mq5> <mq2> <temp> <temp_valid>".
 *
 * A negative concentration (below the zero offset) prints as 0: the line uses
 * unsigned numbers only, and the detector treats it as clean air anyway.
 *
 * @param status  Snapshot to print.
 * @param write   Transmit function.
 * @return GG_OK or the transmit error.
 * @req REQ-LOG-005
 */
static gg_status_t print_status(const cli_status_t *status, cli_write_fn write)
{
    cli_out_t out;

    out.len = 0u;
    out_text(&out, "STATUS ");
    out_uint32(&out, status->state);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, non_negative(status->conc));
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, status->raw_mq5);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, status->raw_mq2);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, status->raw_temp);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, status->temp_valid ? 1u : 0u);
    out_byte(&out, CLI_ASCII_CR);
    out_byte(&out, CLI_ASCII_LF);
    return out_flush(&out, write);
}

/**
 * @brief Print the `cfg` line: "CFG <al1> <al2> <hysteresis> <warmup_s> <zero_mq5> <zero_mq2> <source>".
 *
 * Validation (REQ-CFG-003) never lets a negative value through; one would print
 * as 0, as in the `status` line.
 *
 * @param config  Configuration to print.
 * @param write   Transmit function.
 * @return GG_OK or the transmit error.
 * @req REQ-LOG-006
 */
static gg_status_t print_config(const cli_config_t *config, cli_write_fn write)
{
    cli_out_t out;

    out.len = 0u;
    out_text(&out, "CFG ");
    out_uint32(&out, non_negative(config->al1));
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, non_negative(config->al2));
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, non_negative(config->hysteresis));
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, config->warmup_s);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, config->zero_mq5);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, config->zero_mq2);
    out_byte(&out, CLI_ASCII_SPACE);
    out_uint32(&out, config->source);
    out_byte(&out, CLI_ASCII_CR);
    out_byte(&out, CLI_ASCII_LF);
    return out_flush(&out, write);
}

/** @brief Run the command of the finished line. An empty line does nothing. */
static gg_status_t run_line(cli_t *cli, cli_write_fn write)
{
    gg_status_t status = GG_OK;
    cli_out_t err;

    if (line_is(cli, "log")) {
        status = start_dump(cli);
    } else if (line_is(cli, "status")) {
        status = print_status(&cli->status, write);
    } else if (line_is(cli, "cfg")) {
        status = print_config(&cli->config, write);
    } else if (cli->len > 0u) {
        err.len = 0u;
        out_text(&err, "ERR\r\n");
        status = out_flush(&err, write);
    } else {
        /* Empty line: nothing to answer. */
    }
    return status;
}

gg_status_t cli_init(cli_t *cli)
{
    gg_status_t status = GG_OK;

    if (cli == NULL) {
        status = GG_ERR_NULL;
    } else {
        cli->len = 0u;
        cli->dumping = false;
        cli->dump_head = 0u;
        cli->dump_index = 0u;
        cli->status.state = 0u;
        cli->status.conc = 0;
        cli->status.raw_mq5 = 0u;
        cli->status.raw_mq2 = 0u;
        cli->status.raw_temp = 0u;
        cli->status.temp_valid = false;
        cli->config.al1 = 0;
        cli->config.al2 = 0;
        cli->config.hysteresis = 0;
        cli->config.warmup_s = 0u;
        cli->config.zero_mq5 = 0u;
        cli->config.zero_mq2 = 0u;
        cli->config.source = 0u;
    }
    return status;
}

gg_status_t cli_set_status(cli_t *cli, const cli_status_t *status)
{
    gg_status_t result = GG_OK;

    if ((cli == NULL) || (status == NULL)) {
        result = GG_ERR_NULL;
    } else {
        cli->status = *status;
    }
    return result;
}

gg_status_t cli_set_config(cli_t *cli, const cli_config_t *config)
{
    gg_status_t result = GG_OK;

    if ((cli == NULL) || (config == NULL)) {
        result = GG_ERR_NULL;
    } else {
        cli->config = *config;
    }
    return result;
}

gg_status_t cli_feed(cli_t *cli, uint8_t byte, cli_write_fn write)
{
    gg_status_t status = GG_OK;

    if ((cli == NULL) || (write == NULL)) {
        status = GG_ERR_NULL;
    } else if (byte == CLI_ASCII_CR) {
        /* Carriage returns are ignored: the line ends on the newline. */
    } else if (byte == CLI_ASCII_LF) {
        status = run_line(cli, write);
        cli->len = 0u;
    } else {
        if (cli->len < CLI_LINE_MAX) {
            cli->line[cli->len] = byte;
            cli->len++;
        }
    }
    return status;
}

gg_status_t cli_poll(cli_t *cli, cli_write_fn write)
{
    gg_status_t status = GG_OK;

    if ((cli == NULL) || (write == NULL)) {
        status = GG_ERR_NULL;
    } else if (!cli->dumping) {
        /* No dump: nothing to send. */
    } else if (cli->dump_index < EVENTLOG_ENTRIES) {
        status = dump_next(cli, write);
    } else {
        status = print_end(write);
        if (status == GG_OK) {
            cli->dumping = false;
        }
    }
    return status;
}
