#include "mcp23017_io.h"

#include <string.h>

#if defined(__has_include)
#  if __has_include("migry_config.h")
#    include "migry_config.h"
#  endif
#endif

#ifndef MIGRY_HOST_TEST
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

#ifndef MIGRY_PIN_I2C_SDA
#define MIGRY_PIN_I2C_SDA 8u
#endif
#ifndef MIGRY_PIN_I2C_SCL
#define MIGRY_PIN_I2C_SCL 9u
#endif
#ifndef MIGRY_I2C_BAUD
#define MIGRY_I2C_BAUD 400000u
#endif
#ifndef MIGRY_MCP23017_ADDR
#define MIGRY_MCP23017_ADDR 0x20u
#endif
#endif /* !MIGRY_HOST_TEST */

uint16_t migry_mcp_decode_inputs(uint8_t gpioa, uint8_t gpiob) {
    /* Active-low inputs: bit == 0 means pressed -> invert to 1 = pressed */
    uint16_t sw1_to_7 = (uint16_t)((uint8_t)(~gpioa) & 0x7Fu);               /* GPA0..6 -> bits 0..6 */
    uint16_t sw8      = (uint16_t)(((uint8_t)(~gpiob) & 0x01u) << 7);        /* GPB0    -> bit 7     */
    uint16_t rec      = (uint16_t)((((uint8_t)(~gpiob) >> 1) & 0x01u) << 8); /* GPB1    -> bit 8     */
    return (uint16_t)(sw1_to_7 | sw8 | rec);
}

void migry_mcp_encode_outputs(const migry_mcp_outputs_t *out,
                              uint8_t *olata, uint8_t *olatb) {
    uint8_t a = 0x00u;
    uint8_t b = 0x00u;

    if (out != NULL) {
        if (out->pad1) {
            a |= MIGRY_MCP_GPA_PAD1_MASK;
        }
        if (out->pad2) {
            b |= MIGRY_MCP_GPB_PAD2_MASK;
        }
        if (out->pad3) {
            b |= MIGRY_MCP_GPB_PAD3_MASK;
        }
        if (out->relay) {
            b |= MIGRY_MCP_GPB_RELAY_MASK;
        }
        if (out->xsmt) {
            b |= MIGRY_MCP_GPB_XSMT_MASK;
        }
    }

    /* GPB6 and GPB7 remain 0 (LOW) to honor Rev.D errata & unused pin policy */
    if (olata != NULL) {
        *olata = a;
    }
    if (olatb != NULL) {
        *olatb = b;
    }
}

void migry_mcp_outputs_from_state_sync(const migry_state_sync_t *sync,
                                       migry_mcp_outputs_t *out) {
    if (out == NULL) {
        return;
    }
    if (sync == NULL) {
        memset(out, 0, sizeof(*out));
        return;
    }
    out->pad1  = (sync->pad_mask & MIGRY_PAD_CH1_MASK) != 0u;
    out->pad2  = (sync->pad_mask & MIGRY_PAD_CH2_MASK) != 0u;
    out->pad3  = (sync->pad_mask & MIGRY_PAD_CH3_MASK) != 0u;
    out->relay = (sync->relay & MIGRY_RELAY_EFFECT_ON) != 0u;
    out->xsmt  = (sync->relay & MIGRY_RELAY_XSMT_UNMUTE) != 0u;
}

void migry_debounce_init(migry_debounce_t *db) {
    if (db == NULL) {
        return;
    }
    memset(db, 0, sizeof(*db));
}

size_t migry_debounce_update(migry_debounce_t *db,
                             uint16_t raw_pressed_mask,
                             uint32_t now_ms,
                             migry_key_evt_t *out_events,
                             size_t max_events) {
    if (db == NULL) {
        return 0u;
    }

    size_t count = 0u;

    if (!db->initialized) {
        for (uint8_t k = 0u; k < (uint8_t)MIGRY_KEY_COUNT; ++k) {
            bool raw = ((raw_pressed_mask >> k) & 1u) != 0u;
            db->ch[k].stable_pressed = raw;
            db->ch[k].last_raw = raw;
            db->ch[k].last_change_ms = now_ms;
            db->ch[k].press_time_ms = now_ms;
            db->ch[k].long_press_sent = raw; /* Do not fire phantom long-press on boot-held key */
        }
        db->initialized = true;
        return 0u;
    }

    for (uint8_t k = 0u; k < (uint8_t)MIGRY_KEY_COUNT; ++k) {
        migry_debounce_ch_t *c = &db->ch[k];
        bool raw = ((raw_pressed_mask >> k) & 1u) != 0u;

        if (raw != c->last_raw) {
            c->last_raw = raw;
            c->last_change_ms = now_ms;
        } else if (raw != c->stable_pressed) {
            if ((uint32_t)(now_ms - c->last_change_ms) >= MIGRY_DEBOUNCE_MS) {
                c->stable_pressed = raw;
                if (raw) {
                    c->press_time_ms = now_ms;
                    c->long_press_sent = false;
                    if (out_events != NULL && count < max_events) {
                        out_events[count].key_id = (migry_key_id_t)k;
                        out_events[count].event_type = MIGRY_EVT_PRESS;
                        count++;
                    }
                } else {
                    c->long_press_sent = false;
                    if (out_events != NULL && count < max_events) {
                        out_events[count].key_id = (migry_key_id_t)k;
                        out_events[count].event_type = MIGRY_EVT_RELEASE;
                        count++;
                    }
                }
            }
        }

        if (c->stable_pressed && !c->long_press_sent) {
            if ((uint32_t)(now_ms - c->press_time_ms) >= MIGRY_LONG_PRESS_MS) {
                c->long_press_sent = true;
                if (out_events != NULL && count < max_events) {
                    out_events[count].key_id = (migry_key_id_t)k;
                    out_events[count].event_type = MIGRY_EVT_LONG_PRESS;
                    count++;
                }
            }
        }
    }

    return count;
}

#ifndef MIGRY_HOST_TEST
static bool mcp_write_reg_pair(uint8_t start_reg, uint8_t val_a, uint8_t val_b) {
    uint8_t buf[3] = { start_reg, val_a, val_b };
    int ret = i2c_write_blocking(i2c0, (uint8_t)MIGRY_MCP23017_ADDR, buf, 3, false);
    return ret == 3;
}

bool migry_mcp_hw_init(void) {
    i2c_init(i2c0, MIGRY_I2C_BAUD);
    gpio_set_function(MIGRY_PIN_I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(MIGRY_PIN_I2C_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(MIGRY_PIN_I2C_SDA);
    gpio_pull_up(MIGRY_PIN_I2C_SCL);

    /* SAFE BOOT SEQUENCE (mandatory order):
     * 1. Pre-load output latches LOW (XSMT=LOW muted, RELAY=LOW bypass, PAD1..3=LOW)
     * 2. Enable internal pull-ups on input pins (GPA0..6, GPB0..1)
     * 3. Configure IODIR so outputs transition directly from Hi-Z to LOW with zero glitch */
    if (!mcp_write_reg_pair(MIGRY_MCP_REG_OLATA, MIGRY_MCP_SAFE_OLATA, MIGRY_MCP_SAFE_OLATB)) {
        return false;
    }
    if (!mcp_write_reg_pair(MIGRY_MCP_REG_GPPUA, MIGRY_MCP_GPPUA_VAL, MIGRY_MCP_GPPUB_VAL)) {
        return false;
    }
    if (!mcp_write_reg_pair(MIGRY_MCP_REG_IODIRA, MIGRY_MCP_IODIRA_VAL, MIGRY_MCP_IODIRB_VAL)) {
        return false;
    }
    return true;
}

bool migry_mcp_hw_read_inputs(uint16_t *out_pressed_mask) {
    if (out_pressed_mask == NULL) {
        return false;
    }
    uint8_t reg = MIGRY_MCP_REG_GPIOA;
    uint8_t data[2] = { 0xFFu, 0xFFu };

    if (i2c_write_blocking(i2c0, (uint8_t)MIGRY_MCP23017_ADDR, &reg, 1, true) != 1) {
        return false;
    }
    if (i2c_read_blocking(i2c0, (uint8_t)MIGRY_MCP23017_ADDR, data, 2, false) != 2) {
        return false;
    }

    *out_pressed_mask = migry_mcp_decode_inputs(data[0], data[1]);
    return true;
}

bool migry_mcp_hw_write_outputs(const migry_mcp_outputs_t *out) {
    uint8_t olata = 0x00u;
    uint8_t olatb = 0x00u;
    migry_mcp_encode_outputs(out, &olata, &olatb);
    return mcp_write_reg_pair(MIGRY_MCP_REG_OLATA, olata, olatb);
}

bool migry_mcp_hw_enter_safe_standby(void) {
    migry_mcp_outputs_t safe = { false, false, false, false, false };
    return migry_mcp_hw_write_outputs(&safe);
}
#endif /* !MIGRY_HOST_TEST */
