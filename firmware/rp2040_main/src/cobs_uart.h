#ifndef MIGRY_COBS_UART_H
#define MIGRY_COBS_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Pure C COBS codec + CRC8-SMBUS framing + non-blocking RX parser & watchdog
 * Testable on host with -DMIGRY_HOST_TEST
 * ============================================================================ */

/* Encodes src[0..src_len-1] into dst (without trailing 0x00 delimiter).
 * Returns encoded length (> 0) on success, or 0 on error (insufficient dst_cap). */
size_t migry_cobs_encode(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap);

/* Decodes COBS-encoded src[0..src_len-1] (without trailing 0x00) into dst.
 * Returns true on success and sets *out_len; returns false on malformed input
 * (embedded 0x00, truncated block, empty input, or dst_cap overflow). */
bool migry_cobs_decode(const uint8_t *src, size_t src_len,
                       uint8_t *dst, size_t dst_cap, size_t *out_len);

/* Convenience alias for CRC8-SMBUS (poly=0x07, init=0x00). */
static inline uint8_t migry_crc8(const uint8_t *data, size_t len) {
    return migry_crc8_smbus(data, len);
}

/* Builds a complete framed packet: COBS([msg_id | payload | crc8]) + 0x00.
 * Returns total bytes written (including trailing 0x00), or 0 on error. */
size_t migry_frame_encode(uint8_t msg_id, const void *payload, size_t payload_len,
                          uint8_t *out_buf, size_t out_cap);

/* Decodes a single COBS frame (excluding trailing 0x00), validates msg_id,
 * exact payload length, and CRC8-SMBUS. */
bool migry_frame_decode(const uint8_t *cobs_frame, size_t cobs_len,
                        uint8_t *out_msg_id, uint8_t *out_payload,
                        size_t payload_cap, size_t *out_payload_len);

/* Non-blocking UART RX parser + Pi heartbeat watchdog context */
typedef struct {
    uint8_t  rx_buf[MIGRY_RX_MAX_BUFFER_SIZE];
    size_t   rx_len;
    bool     rx_overflow;

    uint8_t  tx_input_seq;
    uint8_t  last_sync_seq;
    uint8_t  rx_err_count;  /* Saturating 0..255 */

    bool     has_state_sync;
    bool     has_meter_tick;
    migry_state_sync_t last_state_sync;
    migry_meter_tick_t last_meter_tick;

    uint32_t last_rx_ms;
    uint32_t watchdog_timeout_ms;
    bool     pi_link_alive;
} migry_uart_ctx_t;

/* Initializes parser/watchdog context (does not touch hardware). */
void migry_uart_ctx_init(migry_uart_ctx_t *ctx, uint32_t watchdog_timeout_ms);

/* Feeds one received byte into the COBS frame accumulator.
 * Returns true if a valid STATE_SYNC or METER_TICK frame was decoded,
 * writing its message ID to *out_msg_id (if non-NULL). */
bool migry_uart_feed_byte(migry_uart_ctx_t *ctx, uint8_t byte,
                          uint32_t now_ms, uint8_t *out_msg_id);

/* Evaluates Pi heartbeat watchdog. Returns true if Pi link is alive;
 * returns false (and clears pi_link_alive) if silent beyond timeout. */
bool migry_uart_watchdog_check(migry_uart_ctx_t *ctx, uint32_t now_ms);

#ifndef MIGRY_HOST_TEST
/* ============================================================================
 * RP2040 Hardware UART0 driver (GP0=TX, GP1=RX, 460800 bps 8N1)
 * ============================================================================ */

typedef void (*migry_on_state_sync_fn)(const migry_state_sync_t *sync, void *user_data);
typedef void (*migry_on_meter_tick_fn)(const migry_meter_tick_t *meter, void *user_data);

void migry_uart_hw_init(migry_uart_ctx_t *ctx);

/* Drains UART0 RX FIFO non-blockingly and dispatches valid frames. */
void migry_uart_poll(migry_uart_ctx_t *ctx, uint32_t now_ms,
                     migry_on_state_sync_fn on_sync,
                     migry_on_meter_tick_fn on_meter,
                     void *user_data);

/* Sends 0x01 INPUT_EVENT over UART0. */
bool migry_uart_send_input_event(migry_uart_ctx_t *ctx,
                                 migry_key_id_t key_id,
                                 migry_event_type_t event_type);

/* Sends 0x02 ACK_HEALTH over UART0. */
bool migry_uart_send_ack_health(migry_uart_ctx_t *ctx,
                                uint8_t hw_flags,
                                uint8_t fw_version);
#endif /* !MIGRY_HOST_TEST */

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_COBS_UART_H */
