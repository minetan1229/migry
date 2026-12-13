#ifndef MIGRY_LED_STRIP_H
#define MIGRY_LED_STRIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 37-LED WS2812B Daisy Chain Layout (docs/ENCLOSURE_SPEC.md Section 2.4)
 *   Index  0..23 (24 LEDs): Outer perimeter ring (Front 8, Right 4, Rear 8, Left 4)
 *   Index 24..31 ( 8 LEDs): Footswitch SW1..SW8 status LEDs
 *   Index 32..35 ( 4 LEDs): Auxiliary PAD1..PAD4 status LEDs
 *   Index 36     ( 1 LED ): Stereo L/R link status LED
 * ============================================================================ */

#if defined(__has_include)
#  if __has_include("migry_config.h")
#    include "migry_config.h"
#  endif
#endif

#ifndef MIGRY_LED_COUNT
#define MIGRY_LED_COUNT          37U
#endif

#define MIGRY_LED_RING_OFFSET    0u
#define MIGRY_LED_RING_COUNT     24u
#define MIGRY_LED_SW_OFFSET      24u
#define MIGRY_LED_SW_COUNT       8u
#define MIGRY_LED_PAD_OFFSET     32u
#define MIGRY_LED_PAD_COUNT      4u
#define MIGRY_LED_LINK_OFFSET    36u

/* Global 5V power rail safety limiter (docs/WIRING_NETLIST.md: 30-50% max) */
#define MIGRY_LED_MAX_BRIGHTNESS     128u  /* Hard cap: ~50% (<= 900 mA @ 37 LEDs) */
#define MIGRY_LED_DEFAULT_BRIGHTNESS 102u  /* Default:  ~40% */

typedef struct {
    uint32_t pixels[MIGRY_LED_COUNT]; /* Packed 24-bit GRB: 0x00GGRRBB */
    uint8_t  brightness;              /* Clamped to [0 .. MIGRY_LED_MAX_BRIGHTNESS] */
} migry_led_strip_t;

/* Pure C RGB->GRB packing & brightness cap (host-testable) */

/* Clamps requested brightness to MIGRY_LED_MAX_BRIGHTNESS (128). */
uint8_t migry_led_clamp_brightness(uint8_t brightness);

/* Scales (r, g, b) by clamped brightness and packs into 24-bit GRB (0x00GGRRBB). */
uint32_t migry_led_pack_grb(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);

/* Formats a 24-bit GRB value for RP2040 PIO MSB-first 24-bit autopull TX FIFO. */
static inline uint32_t migry_led_to_pio_word(uint32_t grb24) {
    return (grb24 & 0x00FFFFFFu) << 8;
}

/* Initializes strip buffer to all-off with clamped brightness. */
void migry_led_strip_init(migry_led_strip_t *strip, uint8_t brightness);

/* Sets global brightness (clamped to MIGRY_LED_MAX_BRIGHTNESS). */
void migry_led_strip_set_brightness(migry_led_strip_t *strip, uint8_t brightness);

/* Sets a single pixel (bounds-checked) using strip's clamped brightness. */
void migry_led_strip_set_rgb(migry_led_strip_t *strip, size_t index,
                             uint8_t r, uint8_t g, uint8_t b);

/* Clears all 37 pixels to black (0x000000). */
void migry_led_strip_clear(migry_led_strip_t *strip);

/* Renders full 37-LED state from Pi STATE_SYNC + METER_TICK snapshots.
 * If pi_link_alive is false, renders a dim amber standby pulse. */
void migry_led_render_state(migry_led_strip_t *strip,
                            const migry_state_sync_t *state,
                            const migry_meter_tick_t *meter,
                            bool pi_link_alive,
                            uint32_t now_ms);

#ifndef MIGRY_HOST_TEST
/* ============================================================================
 * RP2040 PIO1 Hardware Driver (GP15 -> 74AHCT1G125 -> 330R -> WS2812B DIN)
 * ============================================================================ */

bool migry_led_hw_init(migry_led_strip_t *strip, uint8_t brightness);
void migry_led_hw_show(const migry_led_strip_t *strip);
#endif /* !MIGRY_HOST_TEST */

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_LED_STRIP_H */
