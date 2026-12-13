#include "cobs_uart.h"

#include <string.h>

#ifndef MIGRY_HOST_TEST
#if defined(__has_include)
#  if __has_include("migry_config.h")
#    include "migry_config.h"
#  endif
#endif

#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

#ifndef MIGRY_PIN_UART_TX
#define MIGRY_PIN_UART_TX 0u
#endif
#ifndef MIGRY_PIN_UART_RX
#define MIGRY_PIN_UART_RX 1u
#endif
#ifndef MIGRY_UART_BAUD
#define MIGRY_UART_BAUD MIGRY_UART_BAUDRATE
#endif
#endif /* !MIGRY_HOST_TEST */

static void sat_inc_u8(uint8_t *counter) {
    if (*counter < 255u) {
        (*counter)++;
    }
}

size_t migry_cobs_encode(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap) {
    if (dst == NULL || dst_cap == 0u) {
        return 0u;
    }
    if (src_len == 0u) {
        dst[0] = 0x01u;
        return 1u;
    }
    if (src == NULL) {
        return 0u;
    }

    size_t code_idx = 0u;
    size_t write_idx = 1u;
    uint8_t code = 1u;

    for (size_t i = 0u; i < src_len; ++i) {
        if (src[i] == 0x00u) {
            dst[code_idx] = code;
            if (write_idx >= dst_cap) {
                return 0u;
            }
            code_idx = write_idx++;
            code = 1u;
        } else {
            if (write_idx >= dst_cap) {
                return 0u;
            }
            dst[write_idx++] = src[i];
            code++;
            if (code == 0xFFu) {
                dst[code_idx] = code;
                if (i + 1u < src_len) {
                    if (write_idx >= dst_cap) {
                        return 0u;
                    }
                    code_idx = write_idx++;
                    code = 1u;
                } else {
                    /* Exact 254-byte non-zero block ending at end of input */
                    return write_idx;
                }
            }
        }
    }

    dst[code_idx] = code;
    return write_idx;
}

bool migry_cobs_decode(const uint8_t *src, size_t src_len,
                       uint8_t *dst, size_t dst_cap, size_t *out_len) {
    if (src == NULL || src_len == 0u || out_len == NULL) {
        return false;
    }
    if (dst == NULL && dst_cap > 0u) {
        return false;
    }

    size_t read_idx = 0u;
    size_t write_idx = 0u;

    while (read_idx < src_len) {
        uint8_t code = src[read_idx++];
        if (code == 0x00u) {
            return false;
        }

        size_t data_bytes = (size_t)(code - 1u);
        if (read_idx + data_bytes > src_len) {
            return false;
        }

        for (size_t i = 0u; i < data_bytes; ++i) {
            uint8_t b = src[read_idx++];
            if (b == 0x00u) {
                return false;
            }
            if (write_idx >= dst_cap) {
                return false;
            }
            dst[write_idx++] = b;
        }

        /* Append implicit zero unless code was 0xFF or we reached end of frame */
        if (code < 0xFFu && read_idx < src_len) {
            if (write_idx >= dst_cap) {
                return false;
            }
            dst[write_idx++] = 0x00u;
        }
    }

    *out_len = write_idx;
    return true;
}

size_t migry_frame_encode(uint8_t msg_id, const void *payload, size_t payload_len,
                          uint8_t *out_buf, size_t out_cap) {
    size_t expected_len = migry_msg_payload_len(msg_id);
    if (expected_len == 0u || payload_len != expected_len || payload == NULL || out_buf == NULL) {
        return 0u;
    }

    size_t raw_len = 1u + payload_len + 1u; /* msg_id + payload + crc8 */
    if (raw_len > MIGRY_MAX_RAW_FRAME_SIZE) {
        return 0u;
    }

    uint8_t raw[MIGRY_MAX_RAW_FRAME_SIZE];
    raw[0] = msg_id;
    memcpy(&raw[1], payload, payload_len);
    raw[1u + payload_len] = migry_crc8_smbus(raw, 1u + payload_len);

    if (out_cap < 2u) {
        return 0u;
    }

    size_t encoded_len = migry_cobs_encode(raw, raw_len, out_buf, out_cap - 1u);
    if (encoded_len == 0u) {
        return 0u;
    }

    out_buf[encoded_len] = MIGRY_FRAME_DELIMITER;
    return encoded_len + 1u;
}

bool migry_frame_decode(const uint8_t *cobs_frame, size_t cobs_len,
                        uint8_t *out_msg_id, uint8_t *out_payload,
                        size_t payload_cap, size_t *out_payload_len) {
    if (cobs_frame == NULL || cobs_len == 0u || out_msg_id == NULL ||
        out_payload == NULL || out_payload_len == NULL) {
        return false;
    }

    uint8_t raw[MIGRY_MAX_RAW_FRAME_SIZE];
    size_t raw_len = 0u;
    if (!migry_cobs_decode(cobs_frame, cobs_len, raw, sizeof(raw), &raw_len)) {
        return false;
    }

    if (raw_len < 2u) {
        return false;
    }

    uint8_t msg_id = raw[0];
    size_t expected_len = migry_msg_payload_len(msg_id);
    if (expected_len == 0u || raw_len != (1u + expected_len + 1u)) {
        return false;
    }

    uint8_t expected_crc = migry_crc8_smbus(raw, 1u + expected_len);
    uint8_t received_crc = raw[1u + expected_len];
    if (expected_crc != received_crc) {
        return false;
    }

    if (expected_len > payload_cap) {
        return false;
    }

    *out_msg_id = msg_id;
    memcpy(out_payload, &raw[1], expected_len);
    *out_payload_len = expected_len;
    return true;
}

void migry_uart_ctx_init(migry_uart_ctx_t *ctx, uint32_t watchdog_timeout_ms) {
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->watchdog_timeout_ms = (watchdog_timeout_ms > 0u)
                                   ? watchdog_timeout_ms
                                   : MIGRY_WATCHDOG_TIMEOUT_MS;
    ctx->last_meter_tick.tuner_note = MIGRY_TUNER_NOTE_NONE;
    ctx->last_meter_tick.cpu_pct = MIGRY_CPU_PCT_UNKNOWN;
}

bool migry_uart_feed_byte(migry_uart_ctx_t *ctx, uint8_t byte,
                          uint32_t now_ms, uint8_t *out_msg_id) {
    if (ctx == NULL) {
        return false;
    }

    if (byte == MIGRY_FRAME_DELIMITER) {
        if (ctx->rx_overflow) {
            ctx->rx_overflow = false;
            ctx->rx_len = 0u;
            sat_inc_u8(&ctx->rx_err_count);
            return false;
        }
        if (ctx->rx_len == 0u) {
            /* Ignore consecutive or leading delimiters */
            return false;
        }

        uint8_t msg_id = 0u;
        uint8_t payload[MIGRY_MAX_RAW_FRAME_SIZE];
        size_t payload_len = 0u;
        bool ok = migry_frame_decode(ctx->rx_buf, ctx->rx_len,
                                     &msg_id, payload, sizeof(payload), &payload_len);
        ctx->rx_len = 0u;

        if (!ok) {
            sat_inc_u8(&ctx->rx_err_count);
            return false;
        }

        if (msg_id == MIGRY_MSG_STATE_SYNC && payload_len == sizeof(migry_state_sync_t)) {
            memcpy(&ctx->last_state_sync, payload, sizeof(migry_state_sync_t));
            ctx->last_sync_seq = ctx->last_state_sync.seq;
            ctx->has_state_sync = true;
            ctx->last_rx_ms = now_ms;
            ctx->pi_link_alive = true;
            if (out_msg_id != NULL) {
                *out_msg_id = msg_id;
            }
            return true;
        }

        if (msg_id == MIGRY_MSG_METER_TICK && payload_len == sizeof(migry_meter_tick_t)) {
            memcpy(&ctx->last_meter_tick, payload, sizeof(migry_meter_tick_t));
            ctx->has_meter_tick = true;
            ctx->last_rx_ms = now_ms;
            ctx->pi_link_alive = true;
            if (out_msg_id != NULL) {
                *out_msg_id = msg_id;
            }
            return true;
        }

        /* Unexpected message direction/type on RP2040 RX */
        sat_inc_u8(&ctx->rx_err_count);
        return false;
    }

    /* Non-delimiter byte: accumulate up to MIGRY_RX_MAX_BUFFER_SIZE (64 B) */
    if (!ctx->rx_overflow) {
        if (ctx->rx_len < MIGRY_RX_MAX_BUFFER_SIZE) {
            ctx->rx_buf[ctx->rx_len++] = byte;
        } else {
            ctx->rx_overflow = true;
        }
    }
    return false;
}

bool migry_uart_watchdog_check(migry_uart_ctx_t *ctx, uint32_t now_ms) {
    if (ctx == NULL || !ctx->pi_link_alive) {
        return false;
    }
    if ((uint32_t)(now_ms - ctx->last_rx_ms) >= ctx->watchdog_timeout_ms) {
        ctx->pi_link_alive = false;
        return false;
    }
    return true;
}

#ifndef MIGRY_HOST_TEST
void migry_uart_hw_init(migry_uart_ctx_t *ctx) {
    migry_uart_ctx_init(ctx, MIGRY_WATCHDOG_TIMEOUT_MS);

    uart_init(uart0, MIGRY_UART_BAUD);
    gpio_set_function(MIGRY_PIN_UART_TX, GPIO_FUNC_UART);
    gpio_set_function(MIGRY_PIN_UART_RX, GPIO_FUNC_UART);
    uart_set_hw_flow(uart0, false, false);
    uart_set_format(uart0, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(uart0, true);
}

void migry_uart_poll(migry_uart_ctx_t *ctx, uint32_t now_ms,
                     migry_on_state_sync_fn on_sync,
                     migry_on_meter_tick_fn on_meter,
                     void *user_data) {
    if (ctx == NULL) {
        return;
    }

    while (uart_is_readable(uart0)) {
        uint8_t byte = (uint8_t)uart_getc(uart0);
        uint8_t msg_id = 0u;
        if (migry_uart_feed_byte(ctx, byte, now_ms, &msg_id)) {
            if (msg_id == MIGRY_MSG_STATE_SYNC && on_sync != NULL) {
                on_sync(&ctx->last_state_sync, user_data);
            } else if (msg_id == MIGRY_MSG_METER_TICK && on_meter != NULL) {
                on_meter(&ctx->last_meter_tick, user_data);
            }
        }
    }
}

static bool uart_write_framed(uint8_t msg_id, const void *payload, size_t payload_len) {
    uint8_t tx_buf[MIGRY_MAX_COBS_FRAME_SIZE];
    size_t tx_len = migry_frame_encode(msg_id, payload, payload_len, tx_buf, sizeof(tx_buf));
    if (tx_len == 0u) {
        return false;
    }
    uart_write_blocking(uart0, tx_buf, tx_len);
    return true;
}

bool migry_uart_send_input_event(migry_uart_ctx_t *ctx,
                                 migry_key_id_t key_id,
                                 migry_event_type_t event_type) {
    if (ctx == NULL) {
        return false;
    }
    migry_input_event_t ev;
    ev.seq = ctx->tx_input_seq++;
    ev.key_id = (uint8_t)key_id;
    ev.event_type = (uint8_t)event_type;
    return uart_write_framed(MIGRY_MSG_INPUT_EVENT, &ev, sizeof(ev));
}

bool migry_uart_send_ack_health(migry_uart_ctx_t *ctx,
                                uint8_t hw_flags,
                                uint8_t fw_version) {
    if (ctx == NULL) {
        return false;
    }
    migry_ack_health_t ack;
    ack.last_seq = ctx->last_sync_seq;
    ack.hw_flags = hw_flags;
    ack.uart_rx_err = ctx->rx_err_count;
    ack.fw_version = fw_version;
    return uart_write_framed(MIGRY_MSG_ACK_HEALTH, &ack, sizeof(ack));
}
#endif /* !MIGRY_HOST_TEST */
