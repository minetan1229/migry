#ifndef MIGRY_MCP23017_IO_H
#define MIGRY_MCP23017_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * MCP23017 Rev.D-Safe Pinout & Register Map (docs/WIRING_NETLIST.md Section 4.2)
 *   GPA0..6 : SW1..SW7 inputs (internal pull-up, active-low)
 *   GPA7    : CTRL_PAD1 output (avoids Rev.D GPA7 input errata)
 *   GPB0    : SW8 input (internal pull-up, active-low)
 *   GPB1    : REC input (internal pull-up, active-low)
 *   GPB2    : CTRL_PAD2 output
 *   GPB3    : CTRL_PAD3 output
 *   GPB4    : CTRL_RELAY output (0=true bypass, 1=effect ON)
 *   GPB5    : CTRL_XSMT output  (0=muted, 1=unmuted)
 *   GPB6..7 : Unused outputs driven LOW (avoids Rev.D GPB7 input errata)
 * ============================================================================ */

/* MCP23017 Register Addresses (IOCON.BANK = 0) */
#define MIGRY_MCP_REG_IODIRA    0x00u
#define MIGRY_MCP_REG_IODIRB    0x01u
#define MIGRY_MCP_REG_GPPUA     0x0Cu
#define MIGRY_MCP_REG_GPPUB     0x0Du
#define MIGRY_MCP_REG_GPIOA     0x12u
#define MIGRY_MCP_REG_GPIOB     0x13u
#define MIGRY_MCP_REG_OLATA     0x14u
#define MIGRY_MCP_REG_OLATB     0x15u

/* Rev.D-safe direction & pull-up masks */
#define MIGRY_MCP_IODIRA_VAL    0x7Fu  /* GPA0..6 inputs, GPA7 output */
#define MIGRY_MCP_IODIRB_VAL    0x03u  /* GPB0..1 inputs, GPB2..7 outputs */
#define MIGRY_MCP_GPPUA_VAL     0x7Fu  /* Pull-ups on GPA0..6 */
#define MIGRY_MCP_GPPUB_VAL     0x03u  /* Pull-ups on GPB0..1 */

/* Output bitmasks (distinct from bit-index *_BIT macros in migry_config.h) */
#define MIGRY_MCP_GPA_PAD1_MASK  (1u << 7)
#define MIGRY_MCP_GPB_PAD2_MASK  (1u << 2)
#define MIGRY_MCP_GPB_PAD3_MASK  (1u << 3)
#define MIGRY_MCP_GPB_RELAY_MASK (1u << 4)
#define MIGRY_MCP_GPB_XSMT_MASK  (1u << 5)

/* Safe boot / standby output latch values (XSMT=LOW, RELAY=LOW, PAD1..3=LOW) */
#define MIGRY_MCP_SAFE_OLATA    0x00u
#define MIGRY_MCP_SAFE_OLATB    0x00u

/* Logical output state */
typedef struct {
    bool pad1;   /* GPA7: CH1 -12.7 dB PAD */
    bool pad2;   /* GPB2: CH2 -12.7 dB PAD */
    bool pad3;   /* GPB3: CH3 -12.7 dB PAD */
    bool relay;  /* GPB4: false=true bypass, true=effect ON */
    bool xsmt;   /* GPB5: false=DAC soft mute, true=DAC unmuted */
} migry_mcp_outputs_t;

/* Pure C bit-mapping helpers (host-testable) */

/* Decodes raw MCP23017 GPIOA/GPIOB registers (active-low inputs) into a 9-bit
 * pressed bitmask: bit0..6=SW1..SW7, bit7=SW8, bit8=REC (1=pressed, 0=released). */
uint16_t migry_mcp_decode_inputs(uint8_t gpioa, uint8_t gpiob);

/* Encodes logical output state into MCP23017 OLATA / OLATB register values.
 * Unused output pins (GPB6, GPB7) are always driven LOW. */
void migry_mcp_encode_outputs(const migry_mcp_outputs_t *out,
                              uint8_t *olata, uint8_t *olatb);

/* Extracts logical outputs from a received STATE_SYNC packet. */
void migry_mcp_outputs_from_state_sync(const migry_state_sync_t *sync,
                                       migry_mcp_outputs_t *out);

/* ============================================================================
 * Pure C 20 ms Debounce + Press / Release / Long-Press (600 ms) State Machine
 * ============================================================================ */

typedef struct {
    migry_key_id_t     key_id;
    migry_event_type_t event_type;
} migry_key_evt_t;

typedef struct {
    bool     stable_pressed;
    bool     last_raw;
    bool     long_press_sent;
    uint32_t last_change_ms;
    uint32_t press_time_ms;
} migry_debounce_ch_t;

typedef struct {
    migry_debounce_ch_t ch[MIGRY_KEY_COUNT];
    bool                initialized;
} migry_debounce_t;

void migry_debounce_init(migry_debounce_t *db);

/* Updates all 9 switch channels with raw_pressed_mask (1=pressed) at now_ms.
 * Writes generated events to out_events[0..max_events-1] and returns count. */
size_t migry_debounce_update(migry_debounce_t *db,
                             uint16_t raw_pressed_mask,
                             uint32_t now_ms,
                             migry_key_evt_t *out_events,
                             size_t max_events);

#ifndef MIGRY_HOST_TEST
/* ============================================================================
 * RP2040 Hardware I2C0 Driver (GP8=SDA, GP9=SCL, 400 kHz, addr 0x20)
 * ============================================================================ */

/* Initializes I2C0 and configures MCP23017 with safe boot sequence:
 * OLATA/OLATB = 0x00 FIRST (XSMT=LOW, RELAY=LOW, PAD1..3=LOW),
 * then GPPUA/GPPUB, then IODIRA/IODIRB.
 * Returns true if MCP23017 acknowledged all writes. */
bool migry_mcp_hw_init(void);

/* Reads GPIOA and GPIOB in a single burst and returns decoded pressed mask. */
bool migry_mcp_hw_read_inputs(uint16_t *out_pressed_mask);

/* Writes OLATA and OLATB to reflect requested outputs. */
bool migry_mcp_hw_write_outputs(const migry_mcp_outputs_t *out);

/* Forces safe standby state (XSMT=LOW, RELAY=LOW, PAD1..3=LOW). */
bool migry_mcp_hw_enter_safe_standby(void);
#endif /* !MIGRY_HOST_TEST */

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_MCP23017_IO_H */
