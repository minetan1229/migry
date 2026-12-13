#include "ips_display.h"

#include <stdio.h>
#include <string.h>

#if defined(__has_include)
#  if __has_include("migry_config.h")
#    include "migry_config.h"
#  endif
#endif

#ifndef MIGRY_HOST_TEST
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#ifndef MIGRY_PIN_IPS_SCK
#define MIGRY_PIN_IPS_SCK  10u
#endif
#ifndef MIGRY_PIN_IPS_MOSI
#define MIGRY_PIN_IPS_MOSI 11u
#endif
#ifndef MIGRY_PIN_IPS_DC
#define MIGRY_PIN_IPS_DC   12u
#endif
#ifndef MIGRY_PIN_IPS_CS
#define MIGRY_PIN_IPS_CS   13u
#endif
#ifndef MIGRY_PIN_IPS_BL
#define MIGRY_PIN_IPS_BL   14u
#endif

#ifndef MIGRY_IPS_SPI_BAUD
#define MIGRY_IPS_SPI_BAUD (32u * 1000u * 1000u) /* 32 MHz SPI1 */
#endif

/* ST7789V command set */
#define ST7789_SWRESET 0x01u
#define ST7789_SLPOUT  0x11u
#define ST7789_NORON   0x13u
#define ST7789_INVON   0x21u
#define ST7789_DISPON  0x29u
#define ST7789_CASET   0x2Au
#define ST7789_RASET   0x2Bu
#define ST7789_RAMWR   0x2Cu
#define ST7789_MADCTL  0x36u
#define ST7789_COLMOD  0x3Au
#endif /* !MIGRY_HOST_TEST */

/* Compact 5x7 ASCII bitmap font (0x20 ' ' .. 0x7E '~', 5 columns per glyph, LSB=top) */
static const uint8_t k_font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* '\'' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}  /* '~' */
};

const uint8_t *migry_ips_font_glyph(char c) {
    unsigned char uc = (unsigned char)c;
    if (uc < 0x20u || uc > 0x7Eu) {
        return k_font5x7[0];
    }
    return k_font5x7[uc - 0x20u];
}

void migry_ips_note_name(uint8_t midi_note, char out[4]) {
    static const char *k_notes[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    if (out == NULL) {
        return;
    }
    if (midi_note > 127u) {
        out[0] = '-';
        out[1] = '-';
        out[2] = '-';
        out[3] = '\0';
        return;
    }
    int octave = ((int)midi_note / 12) - 1;
    const char *n = k_notes[midi_note % 12u];
    (void)snprintf(out, 4u, "%s%d", n, octave);
}

#ifndef MIGRY_HOST_TEST

/* Per docs/WIRING_NETLIST.md Section 4.1 & migry_config.h, if MIGRY_PIN_IPS_RES
 * is defined and equals MIGRY_PIN_IPS_CS (GP13), GP13 drives hardware RES and
 * display CS is tied to DGND. Otherwise GP13 is toggled as SPI CS. */
#if defined(MIGRY_PIN_IPS_RES) && (MIGRY_PIN_IPS_RES == MIGRY_PIN_IPS_CS)
#define MIGRY_IPS_USE_GP13_AS_RES 1
#else
#define MIGRY_IPS_USE_GP13_AS_RES 0
#endif

static inline void ips_cs_select(void) {
#if !MIGRY_IPS_USE_GP13_AS_RES
    gpio_put(MIGRY_PIN_IPS_CS, 0);
#endif
}

static inline void ips_cs_deselect(void) {
#if !MIGRY_IPS_USE_GP13_AS_RES
    gpio_put(MIGRY_PIN_IPS_CS, 1);
#endif
}

static void ips_write_cmd(uint8_t cmd) {
    gpio_put(MIGRY_PIN_IPS_DC, 0);
    ips_cs_select();
    spi_write_blocking(spi1, &cmd, 1);
    ips_cs_deselect();
}

static void ips_write_data(const uint8_t *data, size_t len) {
    if (len == 0u) {
        return;
    }
    gpio_put(MIGRY_PIN_IPS_DC, 1);
    ips_cs_select();
    spi_write_blocking(spi1, data, len);
    ips_cs_deselect();
}

static void ips_write_u8(uint8_t val) {
    ips_write_data(&val, 1u);
}

static void ips_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    uint8_t col[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)(x0 & 0xFFu),
        (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFFu)
    };
    uint8_t row[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFFu),
        (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFFu)
    };
    ips_write_cmd(ST7789_CASET);
    ips_write_data(col, 4u);
    ips_write_cmd(ST7789_RASET);
    ips_write_data(row, 4u);
    ips_write_cmd(ST7789_RAMWR);
}

void migry_ips_set_backlight(migry_ips_t *ips, uint8_t pct) {
    if (pct > 100u) {
        pct = 100u;
    }
    uint slice = pwm_gpio_to_slice_num(MIGRY_PIN_IPS_BL);
    uint chan  = pwm_gpio_to_channel(MIGRY_PIN_IPS_BL);
    uint16_t level = (uint16_t)(((uint32_t)pct * 1000u) / 100u);
    pwm_set_chan_level(slice, chan, level);
    if (ips != NULL) {
        ips->backlight_pct = pct;
    }
}

bool migry_ips_hw_init(migry_ips_t *ips, uint8_t backlight_pct) {
    spi_init(spi1, MIGRY_IPS_SPI_BAUD);
    spi_set_format(spi1, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
    gpio_set_function(MIGRY_PIN_IPS_SCK, GPIO_FUNC_SPI);
    gpio_set_function(MIGRY_PIN_IPS_MOSI, GPIO_FUNC_SPI);

    gpio_init(MIGRY_PIN_IPS_DC);
    gpio_set_dir(MIGRY_PIN_IPS_DC, GPIO_OUT);
    gpio_put(MIGRY_PIN_IPS_DC, 0);

    gpio_init(MIGRY_PIN_IPS_CS);
    gpio_set_dir(MIGRY_PIN_IPS_CS, GPIO_OUT);
#if MIGRY_IPS_USE_GP13_AS_RES
    /* Hardware reset pulse when GP13 drives ST7789 RES (CS tied to DGND) */
    gpio_put(MIGRY_PIN_IPS_CS, 0);
    sleep_ms(20);
    gpio_put(MIGRY_PIN_IPS_CS, 1);
    sleep_ms(120);
#else
    gpio_put(MIGRY_PIN_IPS_CS, 1);
#endif

    /* PWM Backlight on GP14 */
    gpio_set_function(MIGRY_PIN_IPS_BL, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(MIGRY_PIN_IPS_BL);
    pwm_set_wrap(slice, 1000u);
    pwm_set_clkdiv(slice, 12.5f); /* ~10 kHz PWM @ 125 MHz sysclk */
    pwm_set_enabled(slice, true);
    migry_ips_set_backlight(ips, 0u);

    /* ST7789V init sequence */
    ips_write_cmd(ST7789_SWRESET);
    sleep_ms(120);
    ips_write_cmd(ST7789_SLPOUT);
    sleep_ms(120);
    ips_write_cmd(ST7789_COLMOD);
    ips_write_u8(0x55u); /* 16-bit RGB565 */
    ips_write_cmd(ST7789_MADCTL);
    ips_write_u8(0x00u);
    ips_write_cmd(ST7789_INVON);
    ips_write_cmd(ST7789_NORON);
    ips_write_cmd(ST7789_DISPON);
    sleep_ms(20);

    migry_ips_fill_rect(0u, 0u, MIGRY_IPS_WIDTH, MIGRY_IPS_HEIGHT, MIGRY_COLOR_BG);
    migry_ips_set_backlight(ips, backlight_pct);

    if (ips != NULL) {
        ips->initialized = true;
        ips->last_page = 0xFFu;
        ips->force_full_redraw = true;
    }
    return true;
}

void migry_ips_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
    if (x >= MIGRY_IPS_WIDTH || y >= MIGRY_IPS_HEIGHT || w == 0u || h == 0u) {
        return;
    }
    if ((uint32_t)x + w > MIGRY_IPS_WIDTH) {
        w = (uint16_t)(MIGRY_IPS_WIDTH - x);
    }
    if ((uint32_t)y + h > MIGRY_IPS_HEIGHT) {
        h = (uint16_t)(MIGRY_IPS_HEIGHT - y);
    }

    ips_set_window(x, y, (uint16_t)(x + w - 1u), (uint16_t)(y + h - 1u));

    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)(color & 0xFFu);
    uint8_t line_buf[64 * 2];
    for (size_t i = 0u; i < 64u; ++i) {
        line_buf[i * 2u]      = hi;
        line_buf[i * 2u + 1u] = lo;
    }

    uint32_t remaining = (uint32_t)w * (uint32_t)h;
    gpio_put(MIGRY_PIN_IPS_DC, 1);
    ips_cs_select();
    while (remaining > 0u) {
        uint32_t chunk = (remaining > 64u) ? 64u : remaining;
        spi_write_blocking(spi1, line_buf, chunk * 2u);
        remaining -= chunk;
    }
    ips_cs_deselect();
}

void migry_ips_draw_char(uint16_t x, uint16_t y, char c,
                         uint16_t fg, uint16_t bg, uint8_t scale) {
    if (scale == 0u) {
        scale = 1u;
    }
    const uint8_t *glyph = migry_ips_font_glyph(c);

    for (uint8_t col = 0u; col < 5u; ++col) {
        uint8_t bits = glyph[col];
        for (uint8_t row = 0u; row < 7u; ++row) {
            uint16_t px_color = ((bits >> row) & 1u) ? fg : bg;
            migry_ips_fill_rect((uint16_t)(x + col * scale),
                                (uint16_t)(y + row * scale),
                                scale, scale, px_color);
        }
    }
    /* 1-column inter-character spacing */
    migry_ips_fill_rect((uint16_t)(x + 5u * scale), y, scale, (uint16_t)(7u * scale), bg);
}

void migry_ips_draw_text(uint16_t x, uint16_t y, const char *str,
                         uint16_t fg, uint16_t bg, uint8_t scale) {
    if (str == NULL) {
        return;
    }
    if (scale == 0u) {
        scale = 1u;
    }
    uint16_t cx = x;
    uint16_t step = (uint16_t)(6u * scale);
    while (*str != '\0' && cx + step <= MIGRY_IPS_WIDTH) {
        migry_ips_draw_char(cx, y, *str++, fg, bg, scale);
        cx = (uint16_t)(cx + step);
    }
}

static void draw_meter_bar(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           const char *label, uint8_t level) {
    migry_ips_draw_text(x, (uint16_t)(y + 2u), label, MIGRY_COLOR_GRAY, MIGRY_COLOR_BG, 1u);
    uint16_t bar_x = (uint16_t)(x + 36u);
    uint16_t bar_w = (w > 36u) ? (uint16_t)(w - 36u) : 10u;
    uint16_t fill_w = (uint16_t)(((uint32_t)level * bar_w) / 255u);

    uint16_t bar_color = MIGRY_COLOR_GREEN;
    if (level >= 235u) {
        bar_color = MIGRY_COLOR_RED;
    } else if (level >= 190u) {
        bar_color = MIGRY_COLOR_YELLOW;
    }

    if (fill_w > 0u) {
        migry_ips_fill_rect(bar_x, y, fill_w, h, bar_color);
    }
    if (fill_w < bar_w) {
        migry_ips_fill_rect((uint16_t)(bar_x + fill_w), y,
                            (uint16_t)(bar_w - fill_w), h, MIGRY_COLOR_PANEL);
    }
}

static void draw_header(const migry_state_sync_t *state, bool pi_link_alive) {
    migry_ips_fill_rect(0u, 0u, MIGRY_IPS_WIDTH, 30u, MIGRY_COLOR_PANEL);

    char hdr[16];
    uint8_t patch_id = (state != NULL) ? state->patch_id : 0u;
    (void)snprintf(hdr, sizeof(hdr), "P%03u", (unsigned)patch_id);
    migry_ips_draw_text(8u, 8u, hdr, MIGRY_COLOR_CYAN, MIGRY_COLOR_PANEL, 2u);

    if (!pi_link_alive) {
        migry_ips_draw_text(132u, 10u, "STANDBY", MIGRY_COLOR_ORANGE, MIGRY_COLOR_PANEL, 2u);
        return;
    }

    bool fx_on = (state != NULL) && ((state->relay & MIGRY_RELAY_EFFECT_ON) != 0u);
    bool rec   = (state != NULL) && ((state->pad_mask & MIGRY_PAD_REC_ACTIVE) != 0u);

    migry_ips_draw_text(108u, 10u, fx_on ? "FX " : "BYP",
                        fx_on ? MIGRY_COLOR_GREEN : MIGRY_COLOR_RED,
                        MIGRY_COLOR_PANEL, 2u);
    if (rec) {
        migry_ips_draw_text(176u, 10u, "REC", MIGRY_COLOR_RED, MIGRY_COLOR_PANEL, 2u);
    } else {
        migry_ips_draw_text(176u, 10u, "   ", MIGRY_COLOR_PANEL, MIGRY_COLOR_PANEL, 2u);
    }
}

void migry_ips_render(migry_ips_t *ips,
                      const migry_state_sync_t *state,
                      const migry_meter_tick_t *meter,
                      bool pi_link_alive,
                      uint8_t hw_flags) {
    if (ips == NULL || !ips->initialized) {
        return;
    }

    uint8_t page = (state != NULL) ? state->ips_page : (uint8_t)MIGRY_IPS_PAGE_PLAY;
    uint8_t effective_page = (!pi_link_alive || state == NULL) ? 0xFEu : page;
    if (ips->force_full_redraw || effective_page != ips->last_page) {
        migry_ips_fill_rect(0u, 30u, MIGRY_IPS_WIDTH, MIGRY_IPS_HEIGHT - 30u, MIGRY_COLOR_BG);
        ips->last_page = effective_page;
        ips->force_full_redraw = false;
    }

    draw_header(state, pi_link_alive);

    if (!pi_link_alive || state == NULL) {
        migry_ips_draw_text(28u, 96u,  "MIGRY v6.0", MIGRY_COLOR_WHITE, MIGRY_COLOR_BG, 3u);
        migry_ips_draw_text(24u, 136u, "TRUE BYPASS", MIGRY_COLOR_ORANGE, MIGRY_COLOR_BG, 2u);
        migry_ips_draw_text(20u, 168u, "Waiting for Pi...", MIGRY_COLOR_GRAY, MIGRY_COLOR_BG, 2u);
        return;
    }

    char name_buf[MIGRY_PATCH_NAME_LEN + 1u];
    memcpy(name_buf, state->name, MIGRY_PATCH_NAME_LEN);
    name_buf[MIGRY_PATCH_NAME_LEN] = '\0';

    uint8_t in1 = (meter != NULL) ? meter->in1_lvl : 0u;
    uint8_t in2 = (meter != NULL) ? meter->in2_lvl : 0u;
    uint8_t in3 = (meter != NULL) ? meter->in3_lvl : 0u;
    uint8_t out_l = (meter != NULL) ? meter->out_l_lvl : 0u;
    uint8_t out_r = (meter != NULL) ? meter->out_r_lvl : 0u;

    switch ((migry_ips_page_t)page) {
        case MIGRY_IPS_PAGE_PLAY: {
            migry_ips_draw_text(8u, 44u, name_buf, MIGRY_COLOR_WHITE, MIGRY_COLOR_BG, 2u);
            draw_meter_bar(8u,  80u, 224u, 12u, "IN1", in1);
            draw_meter_bar(8u,  98u, 224u, 12u, "IN2", in2);
            draw_meter_bar(8u, 116u, 224u, 12u, "IN3", in3);
            draw_meter_bar(8u, 140u, 224u, 12u, "OUTL", out_l);
            draw_meter_bar(8u, 158u, 224u, 12u, "OUTR", out_r);

            /* Footswitch status row (SW1..SW8) */
            for (uint8_t i = 0u; i < 8u; ++i) {
                bool on = ((state->sw_mask >> i) & 1u) != 0u;
                uint16_t bx = (uint16_t)(8u + i * 28u);
                migry_ips_fill_rect(bx, 192u, 24u, 20u, on ? MIGRY_COLOR_GREEN : MIGRY_COLOR_PANEL);
                char num[2] = { (char)('1' + i), '\0' };
                migry_ips_draw_text((uint16_t)(bx + 9u), 198u, num,
                                    on ? MIGRY_COLOR_BG : MIGRY_COLOR_GRAY,
                                    on ? MIGRY_COLOR_GREEN : MIGRY_COLOR_PANEL, 1u);
            }
            break;
        }

        case MIGRY_IPS_PAGE_METER: {
            migry_ips_draw_text(8u, 40u, "LEVEL METERS", MIGRY_COLOR_CYAN, MIGRY_COLOR_BG, 2u);
            draw_meter_bar(8u,  72u, 224u, 20u, "IN1",  in1);
            draw_meter_bar(8u, 102u, 224u, 20u, "IN2",  in2);
            draw_meter_bar(8u, 132u, 224u, 20u, "IN3",  in3);
            draw_meter_bar(8u, 166u, 224u, 20u, "OUTL", out_l);
            draw_meter_bar(8u, 196u, 224u, 20u, "OUTR", out_r);
            break;
        }

        case MIGRY_IPS_PAGE_TUNER: {
            migry_ips_draw_text(72u, 40u, "TUNER", MIGRY_COLOR_YELLOW, MIGRY_COLOR_BG, 2u);
            uint8_t note = (meter != NULL) ? meter->tuner_note : MIGRY_TUNER_NOTE_NONE;
            int8_t cents = (meter != NULL) ? meter->tuner_cents : 0;
            char nstr[4];
            migry_ips_note_name(note, nstr);

            bool in_tune = (note != MIGRY_TUNER_NOTE_NONE) && (cents >= -3 && cents <= 3);
            migry_ips_draw_text(78u, 80u, nstr,
                                in_tune ? MIGRY_COLOR_GREEN : MIGRY_COLOR_WHITE,
                                MIGRY_COLOR_BG, 5u);

            /* Tuning bar -50..+50 cents */
            migry_ips_fill_rect(20u, 148u, 200u, 18u, MIGRY_COLOR_PANEL);
            migry_ips_fill_rect(119u, 144u, 2u, 26u, MIGRY_COLOR_GREEN);
            if (note != MIGRY_TUNER_NOTE_NONE) {
                int c = cents;
                if (c < -50) c = -50;
                if (c > 50)  c = 50;
                uint16_t marker_x = (uint16_t)(120 + (c * 96) / 50 - 3);
                migry_ips_fill_rect(marker_x, 148u, 6u, 18u,
                                    in_tune ? MIGRY_COLOR_GREEN : MIGRY_COLOR_ORANGE);
                char cstr[12];
                (void)snprintf(cstr, sizeof(cstr), "%+3d c", (int)cents);
                migry_ips_draw_text(84u, 182u, cstr, MIGRY_COLOR_WHITE, MIGRY_COLOR_BG, 2u);
            } else {
                migry_ips_draw_text(76u, 182u, " --- c ", MIGRY_COLOR_GRAY, MIGRY_COLOR_BG, 2u);
            }
            break;
        }

        case MIGRY_IPS_PAGE_SYS:
        default: {
            char line[24];
            migry_ips_draw_text(8u, 40u, "SYSTEM STATUS", MIGRY_COLOR_CYAN, MIGRY_COLOR_BG, 2u);
            uint8_t cpu = (meter != NULL) ? meter->cpu_pct : MIGRY_CPU_PCT_UNKNOWN;
            if (cpu == MIGRY_CPU_PCT_UNKNOWN) {
                (void)snprintf(line, sizeof(line), "DSP CPU: --%%");
            } else {
                (void)snprintf(line, sizeof(line), "DSP CPU: %u%%  ", (unsigned)cpu);
            }
            migry_ips_draw_text(8u, 76u, line, MIGRY_COLOR_WHITE, MIGRY_COLOR_BG, 2u);

            (void)snprintf(line, sizeof(line), "PAD: %c%c%c",
                           (state->pad_mask & MIGRY_PAD_CH1_MASK) ? '1' : '-',
                           (state->pad_mask & MIGRY_PAD_CH2_MASK) ? '2' : '-',
                           (state->pad_mask & MIGRY_PAD_CH3_MASK) ? '3' : '-');
            migry_ips_draw_text(8u, 108u, line, MIGRY_COLOR_YELLOW, MIGRY_COLOR_BG, 2u);

            (void)snprintf(line, sizeof(line), "XSMT:%s",
                           (state->relay & MIGRY_RELAY_XSMT_UNMUTE) ? "ON  " : "MUTE");
            migry_ips_draw_text(8u, 140u, line, MIGRY_COLOR_GREEN, MIGRY_COLOR_BG, 2u);

            (void)snprintf(line, sizeof(line), "HW:0x%02X FW:v%u.%u",
                           (unsigned)hw_flags,
                           (unsigned)(MIGRY_FW_VERSION_BYTE >> 4),
                           (unsigned)(MIGRY_FW_VERSION_BYTE & 0x0Fu));
            migry_ips_draw_text(8u, 172u, line, MIGRY_COLOR_GRAY, MIGRY_COLOR_BG, 2u);
            break;
        }
    }
}
#endif /* !MIGRY_HOST_TEST */
