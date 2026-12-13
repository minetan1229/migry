#ifndef MIGRY_IPS_DISPLAY_H
#define MIGRY_IPS_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ST7789V 240x240 IPS Display Driver (SPI1: GP10..GP14)
 * Dumb-terminal UI renderer driven by Pi STATE_SYNC & METER_TICK snapshots.
 * ============================================================================ */

#define MIGRY_IPS_WIDTH   240u
#define MIGRY_IPS_HEIGHT  240u

/* RGB565 color helper */
static inline uint16_t migry_ips_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((uint16_t)(r & 0xF8u) << 8) |
                      ((uint16_t)(g & 0xFCu) << 3) |
                      ((uint16_t)(b >> 3)));
}

/* Standard UI palette (RGB565) */
#define MIGRY_COLOR_BG       0x0841u  /* Deep charcoal  */
#define MIGRY_COLOR_PANEL    0x18E3u  /* Dark slate     */
#define MIGRY_COLOR_WHITE    0xFFFFu
#define MIGRY_COLOR_GRAY     0x8410u
#define MIGRY_COLOR_GREEN    0x2E6Cu
#define MIGRY_COLOR_YELLOW   0xFE20u
#define MIGRY_COLOR_ORANGE   0xEB24u
#define MIGRY_COLOR_RED      0xE267u
#define MIGRY_COLOR_CYAN     0x367Fu
#define MIGRY_COLOR_BLUE     0x34DBu

/* Pure C helpers (host-testable) */

/* Formats MIDI note (0..127) as null-terminated string (e.g. "A4", "C#3").
 * Writes "---" when midi_note == MIGRY_TUNER_NOTE_NONE or > 127. */
void migry_ips_note_name(uint8_t midi_note, char out[4]);

/* Returns pointer to 5-byte column bitmap for printable ASCII 0x20..0x7E
 * (returns space glyph for unsupported characters). */
const uint8_t *migry_ips_font_glyph(char c);

#ifndef MIGRY_HOST_TEST
/* ============================================================================
 * RP2040 SPI1 + PWM Backlight Hardware API
 * ============================================================================ */

typedef struct {
    bool     initialized;
    uint8_t  backlight_pct;
    uint8_t  last_page;
    bool     force_full_redraw;
} migry_ips_t;

bool migry_ips_hw_init(migry_ips_t *ips, uint8_t backlight_pct);
void migry_ips_set_backlight(migry_ips_t *ips, uint8_t pct);

/* Low-level drawing primitives */
void migry_ips_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void migry_ips_draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t scale);
void migry_ips_draw_text(uint16_t x, uint16_t y, const char *str,
                         uint16_t fg, uint16_t bg, uint8_t scale);

/* Renders the active page from Pi state + meter snapshots. */
void migry_ips_render(migry_ips_t *ips,
                      const migry_state_sync_t *state,
                      const migry_meter_tick_t *meter,
                      bool pi_link_alive,
                      uint8_t hw_flags);
#endif /* !MIGRY_HOST_TEST */

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_IPS_DISPLAY_H */
