/*
 * migry v6.0 - RP2040-Zero Production Main Firmware (src/main.c)
 *
 * Dual-Core Partitioning (docs/REQUIREMENTS.md & docs/PROTOCOL.md):
 *   Core 0 (Real-Time Audio / USB):
 *     - TinyUSB UAC1 3in/2out 48 kHz / 24-bit S24_3LE Async Feedback device
 *     - PIO0 I2S Slave (SM0/SM1 RX DIN1/DIN2, SM2 TX DOUT) + chained ping-pong DMA
 *     - Zero I2C / SPI / UART blocking calls on Core 0
 *
 *   Core 1 (Dumb-Terminal Control & UI):
 *     - I2C0 MCP23017 (0x20, Rev.D-safe): safe boot (XSMT=LOW, RELAY=LOW, PAD=LOW),
 *       5 ms poll + 20 ms debounce + 600 ms long-press -> COBS UART0 INPUT_EVENT (0x01)
 *     - UART0 COBS + CRC8-SMBUS (460800 bps 8N1) <-> Raspberry Pi 4B migry-ctrl:
 *       receives STATE_SYNC (0x10) & METER_TICK (0x11), sends ACK_HEALTH (0x02) @ 1 Hz
 *     - Pi heartbeat watchdog (3000 ms timeout): forces safe standby (XSMT=LOW,
 *       RELAY=LOW true bypass, audio muted, standby amber LEDs & IPS)
 *     - PIO1 WS2812B 37-LED strip (GP15, brightness capped <= 50% for 5V rail safety)
 *     - SPI1 ST7789V 240x240 IPS display (GP10..GP14, PWM backlight)
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "tusb.h"

#if !defined(TUSB_VERSION_NUMBER) || (TUSB_VERSION_NUMBER < 2000)
#error "migry RP2040 main firmware requires TinyUSB >= 0.20.0 (pass -DPICO_TINYUSB_PATH=<path> to cmake)"
#endif

#include "migry_config.h"
#include "protocol.h"
#include "i2s_audio.h"
#include "cobs_uart.h"
#include "mcp23017_io.h"
#include "led_strip.h"
#include "ips_display.h"

/* Core 1 timing intervals (ms) */
#define CORE1_SW_POLL_MS       5u
#define CORE1_UI_RENDER_MS    33u  /* ~30 Hz LED + IPS refresh */

typedef struct {
    migry_uart_ctx_t   uart;
    migry_debounce_t   debounce;
    migry_led_strip_t  leds;
    migry_ips_t        ips;

    migry_state_sync_t state;
    migry_meter_tick_t meter;
    migry_mcp_outputs_t outputs;

    bool mcp_ok;
    bool ips_ok;
    bool led_ok;
    bool in_standby;
    bool ui_dirty;
} core1_ctx_t;

static core1_ctx_t g_c1;

static uint32_t now_ms(void) {
    return to_ms_since_boot(get_absolute_time());
}

static void apply_safe_standby(core1_ctx_t *c1) {
    memset(&c1->outputs, 0, sizeof(c1->outputs)); /* XSMT=0, RELAY=0, PAD1..3=0 */
    migry_audio_set_mute(true);
    if (c1->mcp_ok) {
        (void)migry_mcp_hw_enter_safe_standby();
    }
    c1->in_standby = true;
    c1->ui_dirty   = true;
}

static void on_state_sync(const migry_state_sync_t *sync, void *user_data) {
    core1_ctx_t *c1 = (core1_ctx_t *)user_data;
    c1->state      = *sync;
    c1->in_standby = false;

    migry_mcp_outputs_from_state_sync(sync, &c1->outputs);
    /* Keep audio engine mute aligned with XSMT unmute flag */
    migry_audio_set_mute(!c1->outputs.xsmt);

    if (c1->mcp_ok) {
        (void)migry_mcp_hw_write_outputs(&c1->outputs);
    }
    c1->ui_dirty = true;
}

static void on_meter_tick(const migry_meter_tick_t *meter, void *user_data) {
    core1_ctx_t *c1 = (core1_ctx_t *)user_data;
    c1->meter    = *meter;
    c1->ui_dirty = true;
}

static uint8_t build_hw_flags(const core1_ctx_t *c1) {
    uint8_t flags = 0u;
    if (migry_audio_is_i2s_locked()) {
        flags |= MIGRY_HW_I2S_LOCKED;
    }
    if (migry_audio_is_usb_streaming()) {
        flags |= MIGRY_HW_USB_STREAMING;
    }
    if (c1->mcp_ok) {
        flags |= MIGRY_HW_MCP23017_OK;
    }
    if (c1->ips_ok) {
        flags |= MIGRY_HW_IPS_READY;
    }
    if (c1->led_ok) {
        flags |= MIGRY_HW_LED_ACTIVE;
    }
    return flags;
}

static void core1_entry(void) {
    memset(&g_c1, 0, sizeof(g_c1));
    g_c1.meter.tuner_note = MIGRY_TUNER_NOTE_NONE;
    g_c1.meter.cpu_pct    = MIGRY_CPU_PCT_UNKNOWN;
    g_c1.in_standby       = true;
    g_c1.ui_dirty         = true;

    /* 1. Safe-boot MCP23017 FIRST (XSMT=LOW, RELAY=LOW, PAD1..3=LOW) */
    g_c1.mcp_ok = migry_mcp_hw_init();
    migry_debounce_init(&g_c1.debounce);

    /* 2. Init UART0 COBS link + Pi heartbeat watchdog */
    migry_uart_ctx_init(&g_c1.uart, MIGRY_WATCHDOG_TIMEOUT_MS);
    migry_uart_hw_init(&g_c1.uart);

    /* 3. Init PIO1 WS2812B 37-LED strip (capped brightness) & SPI1 ST7789V IPS */
    g_c1.led_ok = migry_led_hw_init(&g_c1.leds, MIGRY_LED_DEFAULT_BRIGHTNESS);
    g_c1.ips_ok = migry_ips_hw_init(&g_c1.ips, 80u);

    /* Enforce mute + true bypass until Pi sends valid STATE_SYNC */
    apply_safe_standby(&g_c1);

    uint32_t last_sw_ms     = now_ms();
    uint32_t last_health_ms = last_sw_ms;
    uint32_t last_ui_ms     = last_sw_ms;

    while (true) {
        uint32_t t = now_ms();

        /* Non-blocking UART0 RX drain & callback dispatch */
        migry_uart_poll(&g_c1.uart, t, on_state_sync, on_meter_tick, &g_c1);

        /* Pi heartbeat watchdog: enter safe standby if Pi goes silent */
        bool alive = migry_uart_watchdog_check(&g_c1.uart, t);
        if (!alive && !g_c1.in_standby) {
            apply_safe_standby(&g_c1);
        }

        /* 5 ms MCP23017 switch scan + 20 ms debounce + 600 ms long-press */
        if (g_c1.mcp_ok && (uint32_t)(t - last_sw_ms) >= CORE1_SW_POLL_MS) {
            last_sw_ms = t;
            uint16_t raw_pressed = 0u;
            if (migry_mcp_hw_read_inputs(&raw_pressed)) {
                migry_key_evt_t events[MIGRY_KEY_COUNT];
                size_t n = migry_debounce_update(&g_c1.debounce, raw_pressed, t,
                                                 events, MIGRY_KEY_COUNT);
                for (size_t i = 0u; i < n; ++i) {
                    (void)migry_uart_send_input_event(&g_c1.uart,
                                                      events[i].key_id,
                                                      events[i].event_type);
                }
            }
        }

        /* 1 Hz ACK_HEALTH telemetry to Pi */
        if ((uint32_t)(t - last_health_ms) >= MIGRY_HEALTH_PERIOD_MS) {
            last_health_ms = t;
            uint8_t hw_flags = build_hw_flags(&g_c1);
            (void)migry_uart_send_ack_health(&g_c1.uart, hw_flags, MIGRY_FW_VERSION_BYTE);
        }

        /* ~30 Hz LED + IPS refresh (also animates standby pulse when Pi link down) */
        if ((uint32_t)(t - last_ui_ms) >= CORE1_UI_RENDER_MS) {
            last_ui_ms = t;

            /* Fall back to local RP2040 audio meters when Pi METER_TICK is absent */
            migry_meter_tick_t eff_meter = g_c1.meter;
            if (!alive || !g_c1.uart.has_meter_tick) {
                migry_audio_meters_t local_m;
                migry_audio_get_meters(&local_m, true);
                eff_meter.in1_lvl   = local_m.in_lvl[0];
                eff_meter.in2_lvl   = local_m.in_lvl[1];
                eff_meter.in3_lvl   = local_m.in_lvl[2];
                eff_meter.out_l_lvl = local_m.out_lvl[0];
                eff_meter.out_r_lvl = local_m.out_lvl[1];
            }

            if (g_c1.led_ok) {
                migry_led_render_state(&g_c1.leds, &g_c1.state, &eff_meter, alive, t);
                migry_led_hw_show(&g_c1.leds);
            }

            if (g_c1.ips_ok && (g_c1.ui_dirty || !alive)) {
                uint8_t hw_flags = build_hw_flags(&g_c1);
                migry_ips_render(&g_c1.ips, &g_c1.state, &eff_meter, alive, hw_flags);
                g_c1.ui_dirty = false;
            }
        }

        tight_loop_contents();
    }
}

int main(void) {
    /* Core 0: Initialize USB UAC1 3in/2out and PIO0 I2S Slave audio engine first.
     * Audio starts muted until Core 1 receives STATE_SYNC with XSMT unmute. */
    tusb_init();
    migry_audio_init();
    migry_audio_set_mute(true);

    /* Launch Core 1 for non-real-time control, UART, MCP23017, LEDs, and IPS */
    multicore_launch_core1(core1_entry);

    /* Core 0 dedicated real-time audio/USB loop */
    while (true) {
        tud_task();
        migry_audio_task();
    }

    return 0;
}
