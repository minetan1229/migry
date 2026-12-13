#ifndef MIGRY_PROTOCOL_H
#define MIGRY_PROTOCOL_H

#ifndef MIGRY_UART_PROTO_H
#define MIGRY_UART_PROTO_H
#endif

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * migry v6.0 Pi <-> RP2040 Binary Protocol (UART0)
 * Authoritative spec: docs/PROTOCOL.md (Section 3)
 * ============================================================================ */

#define MIGRY_UART_BAUDRATE        460800u
#define MIGRY_FRAME_DELIMITER      0x00u
#define MIGRY_MAX_RAW_FRAME_SIZE   32u
#define MIGRY_MAX_COBS_FRAME_SIZE  36u
#define MIGRY_RX_MAX_BUFFER_SIZE   64u

/* Timing constants (ms) */
#define MIGRY_DEBOUNCE_MS          20u
#define MIGRY_LONG_PRESS_MS        600u
#define MIGRY_HEALTH_PERIOD_MS     1000u  /* 1 Hz ACK_HEALTH */
#define MIGRY_METER_PERIOD_MS      50u    /* 20 Hz METER_TICK */
#define MIGRY_WATCHDOG_TIMEOUT_MS  3000u  /* Safe standby timeout if Pi silent */

/* Firmware version byte: upper 4 bits = Major, lower 4 bits = Minor */
#define MIGRY_FW_VERSION_BYTE      0x10u  /* v1.0 */

/* Message IDs */
typedef enum {
    MIGRY_MSG_INPUT_EVENT = 0x01u,  /* RP2040 -> Pi (3 B)  */
    MIGRY_MSG_ACK_HEALTH  = 0x02u,  /* RP2040 -> Pi (4 B)  */
    MIGRY_MSG_STATE_SYNC  = 0x10u,  /* Pi -> RP2040 (23 B) */
    MIGRY_MSG_METER_TICK  = 0x11u   /* Pi -> RP2040 (8 B)  */
} migry_msg_id_t;

/* Fixed payload lengths (bytes) */
#define MIGRY_PAYLOAD_LEN_INPUT_EVENT  3u
#define MIGRY_PAYLOAD_LEN_ACK_HEALTH   4u
#define MIGRY_PAYLOAD_LEN_STATE_SYNC   23u
#define MIGRY_PAYLOAD_LEN_METER_TICK   8u

/* INPUT_EVENT key_id (0..7 = SW1..SW8, 8 = REC) */
typedef enum {
    MIGRY_KEY_SW1   = 0u,
    MIGRY_KEY_SW2   = 1u,
    MIGRY_KEY_SW3   = 2u,
    MIGRY_KEY_SW4   = 3u,
    MIGRY_KEY_SW5   = 4u,
    MIGRY_KEY_SW6   = 5u,
    MIGRY_KEY_SW7   = 6u,
    MIGRY_KEY_SW8   = 7u,
    MIGRY_KEY_REC   = 8u,
    MIGRY_KEY_COUNT = 9u
} migry_key_id_t;

/* INPUT_EVENT event_type */
typedef enum {
    MIGRY_EVT_PRESS      = 0x01u,
    MIGRY_EVT_RELEASE    = 0x02u,
    MIGRY_EVT_LONG_PRESS = 0x03u
} migry_event_type_t;

/* ACK_HEALTH hw_flags bits */
#define MIGRY_HW_I2S_LOCKED    (1u << 0)
#define MIGRY_HW_USB_STREAMING (1u << 1)
#define MIGRY_HW_MCP23017_OK   (1u << 2)
#define MIGRY_HW_IPS_READY     (1u << 3)
#define MIGRY_HW_LED_ACTIVE    (1u << 4)

/* STATE_SYNC pad_mask bits */
#define MIGRY_PAD_CH1_MASK     (1u << 0)  /* GPA7 */
#define MIGRY_PAD_CH2_MASK     (1u << 1)  /* GPB2 */
#define MIGRY_PAD_CH3_MASK     (1u << 2)  /* GPB3 */
#define MIGRY_PAD_REC_ACTIVE   (1u << 3)  /* Recording active flag */

/* STATE_SYNC relay bits */
#define MIGRY_RELAY_EFFECT_ON   (1u << 0) /* GPB4: 0=bypass, 1=effect ON */
#define MIGRY_RELAY_XSMT_UNMUTE (1u << 1) /* GPB5: 0=mute, 1=output active */

/* STATE_SYNC ips_page values */
typedef enum {
    MIGRY_IPS_PAGE_PLAY  = 0u,
    MIGRY_IPS_PAGE_METER = 1u,
    MIGRY_IPS_PAGE_TUNER = 2u,
    MIGRY_IPS_PAGE_SYS   = 3u
} migry_ips_page_t;

/* STATE_SYNC led_mode values (24-LED outer ring) */
typedef enum {
    MIGRY_LED_MODE_OFF           = 0u,
    MIGRY_LED_MODE_STATIC        = 1u,
    MIGRY_LED_MODE_VU_METER      = 2u,
    MIGRY_LED_MODE_TUNER         = 3u,
    MIGRY_LED_MODE_REC_PULSE_1HZ = 4u
} migry_led_mode_t;

/* METER_TICK sentinel values */
#define MIGRY_TUNER_NOTE_NONE  0xFFu
#define MIGRY_CPU_PCT_UNKNOWN  0xFFu
#define MIGRY_PATCH_NAME_LEN   16u

/* 0x01 INPUT_EVENT (3 B) */
typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint8_t key_id;
    uint8_t event_type;
} migry_input_event_t;

/* 0x02 ACK_HEALTH (4 B) */
typedef struct __attribute__((packed)) {
    uint8_t last_seq;
    uint8_t hw_flags;
    uint8_t uart_rx_err;
    uint8_t fw_version;
} migry_ack_health_t;

/* 0x10 STATE_SYNC (23 B) */
typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint8_t patch_id;
    uint8_t sw_mask;
    uint8_t pad_mask;
    uint8_t relay;
    uint8_t ips_page;
    uint8_t led_mode;
    char    name[MIGRY_PATCH_NAME_LEN];
} migry_state_sync_t;

/* 0x11 METER_TICK (8 B) */
typedef struct __attribute__((packed)) {
    uint8_t in1_lvl;
    uint8_t in2_lvl;
    uint8_t in3_lvl;
    uint8_t out_l_lvl;
    uint8_t out_r_lvl;
    uint8_t tuner_note;
    int8_t  tuner_cents;
    uint8_t cpu_pct;
} migry_meter_tick_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
/* Struct size checks */
_Static_assert(sizeof(migry_input_event_t) == MIGRY_PAYLOAD_LEN_INPUT_EVENT,
               "INPUT_EVENT must be 3 bytes");
_Static_assert(sizeof(migry_ack_health_t)  == MIGRY_PAYLOAD_LEN_ACK_HEALTH,
               "ACK_HEALTH must be 4 bytes");
_Static_assert(sizeof(migry_state_sync_t)  == MIGRY_PAYLOAD_LEN_STATE_SYNC,
               "STATE_SYNC must be 23 bytes");
_Static_assert(sizeof(migry_meter_tick_t)  == MIGRY_PAYLOAD_LEN_METER_TICK,
               "METER_TICK must be 8 bytes");

/* Field offset checks: INPUT_EVENT */
_Static_assert(offsetof(migry_input_event_t, seq)        == 0u, "INPUT_EVENT.seq offset");
_Static_assert(offsetof(migry_input_event_t, key_id)     == 1u, "INPUT_EVENT.key_id offset");
_Static_assert(offsetof(migry_input_event_t, event_type) == 2u, "INPUT_EVENT.event_type offset");

/* Field offset checks: ACK_HEALTH */
_Static_assert(offsetof(migry_ack_health_t, last_seq)    == 0u, "ACK_HEALTH.last_seq offset");
_Static_assert(offsetof(migry_ack_health_t, hw_flags)    == 1u, "ACK_HEALTH.hw_flags offset");
_Static_assert(offsetof(migry_ack_health_t, uart_rx_err) == 2u, "ACK_HEALTH.uart_rx_err offset");
_Static_assert(offsetof(migry_ack_health_t, fw_version)  == 3u, "ACK_HEALTH.fw_version offset");

/* Field offset checks: STATE_SYNC */
_Static_assert(offsetof(migry_state_sync_t, seq)      == 0u, "STATE_SYNC.seq offset");
_Static_assert(offsetof(migry_state_sync_t, patch_id) == 1u, "STATE_SYNC.patch_id offset");
_Static_assert(offsetof(migry_state_sync_t, sw_mask)  == 2u, "STATE_SYNC.sw_mask offset");
_Static_assert(offsetof(migry_state_sync_t, pad_mask) == 3u, "STATE_SYNC.pad_mask offset");
_Static_assert(offsetof(migry_state_sync_t, relay)    == 4u, "STATE_SYNC.relay offset");
_Static_assert(offsetof(migry_state_sync_t, ips_page) == 5u, "STATE_SYNC.ips_page offset");
_Static_assert(offsetof(migry_state_sync_t, led_mode) == 6u, "STATE_SYNC.led_mode offset");
_Static_assert(offsetof(migry_state_sync_t, name)     == 7u, "STATE_SYNC.name offset");

/* Field offset checks: METER_TICK */
_Static_assert(offsetof(migry_meter_tick_t, in1_lvl)     == 0u, "METER_TICK.in1_lvl offset");
_Static_assert(offsetof(migry_meter_tick_t, in2_lvl)     == 1u, "METER_TICK.in2_lvl offset");
_Static_assert(offsetof(migry_meter_tick_t, in3_lvl)     == 2u, "METER_TICK.in3_lvl offset");
_Static_assert(offsetof(migry_meter_tick_t, out_l_lvl)   == 3u, "METER_TICK.out_l_lvl offset");
_Static_assert(offsetof(migry_meter_tick_t, out_r_lvl)   == 4u, "METER_TICK.out_r_lvl offset");
_Static_assert(offsetof(migry_meter_tick_t, tuner_note)  == 5u, "METER_TICK.tuner_note offset");
_Static_assert(offsetof(migry_meter_tick_t, tuner_cents) == 6u, "METER_TICK.tuner_cents offset");
_Static_assert(offsetof(migry_meter_tick_t, cpu_pct)     == 7u, "METER_TICK.cpu_pct offset");
#elif defined(__cplusplus)
static_assert(sizeof(migry_input_event_t) == 3,  "INPUT_EVENT must be 3 bytes");
static_assert(sizeof(migry_ack_health_t)  == 4,  "ACK_HEALTH must be 4 bytes");
static_assert(sizeof(migry_state_sync_t)  == 23, "STATE_SYNC must be 23 bytes");
static_assert(sizeof(migry_meter_tick_t)  == 8,  "METER_TICK must be 8 bytes");
#endif

/* Returns fixed payload size for a known msg_id, or 0 if unknown. */
static inline size_t migry_msg_payload_len(uint8_t msg_id) {
    switch (msg_id) {
        case MIGRY_MSG_INPUT_EVENT: return MIGRY_PAYLOAD_LEN_INPUT_EVENT;
        case MIGRY_MSG_ACK_HEALTH:  return MIGRY_PAYLOAD_LEN_ACK_HEALTH;
        case MIGRY_MSG_STATE_SYNC:  return MIGRY_PAYLOAD_LEN_STATE_SYNC;
        case MIGRY_MSG_METER_TICK:  return MIGRY_PAYLOAD_LEN_METER_TICK;
        default:                    return 0u;
    }
}

/* CRC8-SMBUS / CRC8-CCITT (poly=0x07, init=0x00, RefIn=false, RefOut=false, XorOut=0x00) */
static inline uint8_t migry_crc8_smbus(const uint8_t *data, size_t len) {
    uint8_t crc = 0x00u;
    for (size_t i = 0u; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0u; bit < 8u; ++bit) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x07u) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_PROTOCOL_H */
