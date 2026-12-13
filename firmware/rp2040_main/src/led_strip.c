#include "led_strip.h"

#include <string.h>

#ifndef MIGRY_HOST_TEST
#if defined(__has_include)
#  if __has_include("migry_config.h")
#    include "migry_config.h"
#  endif
#endif

#include "hardware/pio.h"
#include "pico/stdlib.h"
#include "led_strip.pio.h"

#ifndef MIGRY_PIN_LED_DATA
#define MIGRY_PIN_LED_DATA 15u
#endif

static PIO  s_led_pio = NULL;
static uint s_led_sm  = 0u;
static bool s_led_hw_ready = false;
#endif /* !MIGRY_HOST_TEST */

/* Default per-footswitch palette matching docs/PROTOCOL.md Section 1.1 */
static const uint8_t k_sw_colors[MIGRY_LED_SW_COUNT][3] = {
    { 0x2Eu, 0xCCu, 0x71u }, /* SW1: Green  (COMP)    */
    { 0xE6u, 0x7Eu, 0x22u }, /* SW2: Orange (DRV)     */
    { 0x34u, 0x98u, 0xDBu }, /* SW3: Blue   (MOD)     */
    { 0x9Bu, 0x59u, 0xB6u }, /* SW4: Purple (AMB)     */
    { 0x95u, 0xA5u, 0xA6u }, /* SW5: Silver (PATCH -) */
    { 0x95u, 0xA5u, 0xA6u }, /* SW6: Silver (PATCH +) */
    { 0xF1u, 0xC4u, 0x0Fu }, /* SW7: Yellow (TUNER)   */
    { 0xE7u, 0x4Cu, 0x3Cu }  /* SW8: Red    (BYPASS)  */
};

uint8_t migry_led_clamp_brightness(uint8_t brightness) {
    return (brightness > MIGRY_LED_MAX_BRIGHTNESS)
               ? (uint8_t)MIGRY_LED_MAX_BRIGHTNESS
               : brightness;
}

uint32_t migry_led_pack_grb(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness) {
    uint8_t eff = migry_led_clamp_brightness(brightness);
    uint8_t rs = (uint8_t)(((uint16_t)r * (uint16_t)eff) / 255u);
    uint8_t gs = (uint8_t)(((uint16_t)g * (uint16_t)eff) / 255u);
    uint8_t bs = (uint8_t)(((uint16_t)b * (uint16_t)eff) / 255u);
    return ((uint32_t)gs << 16) | ((uint32_t)rs << 8) | (uint32_t)bs;
}

void migry_led_strip_init(migry_led_strip_t *strip, uint8_t brightness) {
    if (strip == NULL) {
        return;
    }
    memset(strip->pixels, 0, sizeof(strip->pixels));
    strip->brightness = migry_led_clamp_brightness(brightness);
}

void migry_led_strip_set_brightness(migry_led_strip_t *strip, uint8_t brightness) {
    if (strip == NULL) {
        return;
    }
    strip->brightness = migry_led_clamp_brightness(brightness);
}

void migry_led_strip_set_rgb(migry_led_strip_t *strip, size_t index,
                             uint8_t r, uint8_t g, uint8_t b) {
    if (strip == NULL || index >= MIGRY_LED_COUNT) {
        return;
    }
    strip->pixels[index] = migry_led_pack_grb(r, g, b, strip->brightness);
}

void migry_led_strip_clear(migry_led_strip_t *strip) {
    if (strip == NULL) {
        return;
    }
    memset(strip->pixels, 0, sizeof(strip->pixels));
}

void migry_led_render_state(migry_led_strip_t *strip,
                            const migry_state_sync_t *state,
                            const migry_meter_tick_t *meter,
                            bool pi_link_alive,
                            uint32_t now_ms) {
    if (strip == NULL) {
        return;
    }

    migry_led_strip_clear(strip);

    if (!pi_link_alive || state == NULL) {
        /* Safe standby: gentle 1 Hz amber heartbeat on outer ring corners */
        uint32_t phase = now_ms % 1000u;
        uint8_t pulse = (phase < 500u) ? (uint8_t)((phase * 80u) / 500u)
                                       : (uint8_t)(((1000u - phase) * 80u) / 500u);
        for (size_t i = 0u; i < MIGRY_LED_RING_COUNT; i += 6u) {
            migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + i, pulse, (uint8_t)(pulse / 3u), 0u);
        }
        return;
    }

    /* 1. Outer 24-LED Ring */
    switch ((migry_led_mode_t)state->led_mode) {
        case MIGRY_LED_MODE_OFF:
            break;

        case MIGRY_LED_MODE_STATIC: {
            bool fx_on = (state->relay & MIGRY_RELAY_EFFECT_ON) != 0u;
            uint8_t r = fx_on ? 0u : 80u;
            uint8_t g = fx_on ? 120u : 20u;
            uint8_t b = fx_on ? 180u : 20u;
            for (size_t i = 0u; i < MIGRY_LED_RING_COUNT; ++i) {
                migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + i, r, g, b);
            }
            break;
        }

        case MIGRY_LED_MODE_VU_METER: {
            uint8_t peak = 0u;
            if (meter != NULL) {
                peak = (meter->out_l_lvl > meter->out_r_lvl) ? meter->out_l_lvl : meter->out_r_lvl;
            }
            size_t lit = ((size_t)peak * MIGRY_LED_RING_COUNT) / 255u;
            for (size_t i = 0u; i < lit; ++i) {
                if (i >= 20u) {
                    migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + i, 255u, 20u, 0u);
                } else if (i >= 14u) {
                    migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + i, 240u, 180u, 0u);
                } else {
                    migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + i, 0u, 200u, 60u);
                }
            }
            break;
        }

        case MIGRY_LED_MODE_TUNER: {
            if (meter != NULL && meter->tuner_note != MIGRY_TUNER_NOTE_NONE) {
                int8_t cents = meter->tuner_cents;
                if (cents < -50) cents = -50;
                if (cents > 50)  cents = 50;
                /* Map -50..+50 cents onto indices 0..23 (center = 11/12) */
                int idx = ((int)(cents + 50) * (int)(MIGRY_LED_RING_COUNT - 1u)) / 100;
                if (cents >= -3 && cents <= 3) {
                    migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + 11u, 0u, 255u, 40u);
                    migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + 12u, 0u, 255u, 40u);
                } else {
                    migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + (size_t)idx, 255u, 60u, 0u);
                }
            }
            break;
        }

        case MIGRY_LED_MODE_REC_PULSE_1HZ: {
            uint32_t phase = now_ms % 1000u;
            uint8_t red = (phase < 500u) ? (uint8_t)(40u + (phase * 215u) / 500u)
                                         : (uint8_t)(40u + ((1000u - phase) * 215u) / 500u);
            for (size_t i = 0u; i < MIGRY_LED_RING_COUNT; ++i) {
                migry_led_strip_set_rgb(strip, MIGRY_LED_RING_OFFSET + i, red, 0u, 0u);
            }
            break;
        }

        default:
            break;
    }

    /* 2. Footswitch LEDs (indices 24..31 = SW1..SW8) */
    for (size_t i = 0u; i < MIGRY_LED_SW_COUNT; ++i) {
        if (((state->sw_mask >> i) & 1u) != 0u) {
            migry_led_strip_set_rgb(strip, MIGRY_LED_SW_OFFSET + i,
                                    k_sw_colors[i][0], k_sw_colors[i][1], k_sw_colors[i][2]);
        }
    }

    /* 3. PAD LEDs (indices 32..35 = PAD1..3 + REC/BANK indicator) */
    for (size_t i = 0u; i < 3u; ++i) {
        if (((state->pad_mask >> i) & 1u) != 0u) {
            /* PAD engaged (-12.7 dB): Amber */
            migry_led_strip_set_rgb(strip, MIGRY_LED_PAD_OFFSET + i, 255u, 140u, 0u);
        } else {
            /* Normal (0 dB): Dim green */
            migry_led_strip_set_rgb(strip, MIGRY_LED_PAD_OFFSET + i, 0u, 40u, 15u);
        }
    }
    if ((state->pad_mask & MIGRY_PAD_REC_ACTIVE) != 0u) {
        migry_led_strip_set_rgb(strip, MIGRY_LED_PAD_OFFSET + 3u, 255u, 0u, 0u);
    }

    /* 4. L/R Link LED (index 36): Cyan when effect active & unmuted */
    if ((state->relay & (MIGRY_RELAY_EFFECT_ON | MIGRY_RELAY_XSMT_UNMUTE)) ==
        (MIGRY_RELAY_EFFECT_ON | MIGRY_RELAY_XSMT_UNMUTE)) {
        migry_led_strip_set_rgb(strip, MIGRY_LED_LINK_OFFSET, 0u, 180u, 220u);
    }
}

#ifndef MIGRY_HOST_TEST
bool migry_led_hw_init(migry_led_strip_t *strip, uint8_t brightness) {
    migry_led_strip_init(strip, brightness);
    s_led_pio = pio1;

    int sm = pio_claim_unused_sm(s_led_pio, false);
    if (sm < 0) {
        return false;
    }
    if (!pio_can_add_program(s_led_pio, &led_strip_program)) {
        pio_sm_unclaim(s_led_pio, (uint)sm);
        return false;
    }

    uint offset = pio_add_program(s_led_pio, &led_strip_program);
    s_led_sm = (uint)sm;
    led_strip_program_init(s_led_pio, s_led_sm, offset, MIGRY_PIN_LED_DATA, 800000.0f);
    s_led_hw_ready = true;

    migry_led_hw_show(strip);
    return true;
}

void migry_led_hw_show(const migry_led_strip_t *strip) {
    if (!s_led_hw_ready || strip == NULL) {
        return;
    }
    for (size_t i = 0u; i < MIGRY_LED_COUNT; ++i) {
        pio_sm_put_blocking(s_led_pio, s_led_sm, migry_led_to_pio_word(strip->pixels[i]));
    }
    /* WS2812B reset/latch pulse (> 50 us low) */
    sleep_us(60);
}
#endif /* !MIGRY_HOST_TEST */
