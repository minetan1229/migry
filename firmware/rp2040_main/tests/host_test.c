/*
 * migry v6.0 - RP2040-Zero Main Firmware Host-Side C11 Unit Test Suite
 *
 * Compiles and verifies all pure-C firmware modules on Linux/macOS without
 * requiring Pico SDK:
 *   gcc -std=c11 -Wall -Wextra -Werror -DMIGRY_HOST_TEST \
 *       -Ifirmware/rp2040_main/include -Ifirmware/rp2040_main/src \
 *       firmware/rp2040_main/tests/host_test.c \
 *       firmware/rp2040_main/src/usb_descriptors.c \
 *       firmware/rp2040_main/src/i2s_audio.c \
 *       firmware/rp2040_main/src/cobs_uart.c \
 *       firmware/rp2040_main/src/mcp23017_io.c \
 *       firmware/rp2040_main/src/led_strip.c \
 *       firmware/rp2040_main/src/ips_display.c \
 *       -o /tmp/migry_rp2040_host_test && /tmp/migry_rp2040_host_test
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "migry_config.h"
#include "usb_descriptors.h"
#include "protocol.h"
#include "i2s_audio.h"
#include "cobs_uart.h"
#include "mcp23017_io.h"
#include "led_strip.h"
#include "ips_display.h"

static void test_uac1_descriptors(void) {
    const uint8_t *dev = tud_descriptor_device_cb();
    const uint8_t *cfg = tud_descriptor_configuration_cb(0u);
    assert(dev != NULL && dev[0] == 18u);
    assert(cfg != NULL && cfg[0] == 9u);
    /* wTotalLength in Configuration Descriptor (bytes 2..3, little-endian) */
    uint16_t total_len = (uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8);
    assert(total_len == 204u);

    /* Product string descriptor (index 2) must be "migry" */
    const uint16_t *prod = tud_descriptor_string_cb(2u, 0x0409u);
    assert(prod != NULL);
    assert((prod[0] & 0xFFu) == (2u + 5u * 2u));
    assert(prod[1] == 'm' && prod[2] == 'i' && prod[3] == 'g' &&
           prod[4] == 'r' && prod[5] == 'y');

    printf("[PASS] UAC1 3in/2out descriptors (dev=18 B, cfg=%u B, product=\"migry\")\n",
           (unsigned)total_len);
}

static void test_audio_pack_unpack_and_feedback(void) {
    /* 3in packing: DIN1=(CH1, CH2), DIN2=(CH3, VREF_2V5 ignored) */
    uint32_t din1_lr[2] = { 0x123456u, 0xFEDCBAu }; /* +0x123456, -0x012346 */
    uint32_t din2_lr[2] = { 0x007F01u, 0x7FFFFFu }; /* CH3=+0x007F01, R ignored */
    uint8_t s24_in[9]   = {0};
    migry_audio_pack_3in_frames(s24_in, din1_lr, din2_lr, 1u, false);
    assert(migry_unpack_s24_3le(&s24_in[0]) == 0x00123456);
    assert(migry_unpack_s24_3le(&s24_in[3]) == -0x00012346);
    assert(migry_unpack_s24_3le(&s24_in[6]) == 0x00007F01);

    /* Mute must zero output */
    uint8_t s24_muted[9];
    memset(s24_muted, 0xAA, sizeof(s24_muted));
    migry_audio_pack_3in_frames(s24_muted, din1_lr, din2_lr, 1u, true);
    for (size_t i = 0; i < sizeof(s24_muted); ++i) {
        assert(s24_muted[i] == 0u);
    }

    /* 2out unpacking -> PIO TX left-justified 32-bit words */
    uint8_t s24_out[6] = {0};
    migry_pack_s24_3le(&s24_out[0], 0x00112233);
    migry_pack_s24_3le(&s24_out[3], -0x00000100);
    uint32_t pio_lr[2] = {0};
    migry_audio_unpack_2out_frames(pio_lr, s24_out, 1u, false);
    assert(pio_lr[0] == 0x11223300u);
    assert(pio_lr[1] == 0xFFFF0000u);

    /* 10.14 Async Feedback PI controller */
    migry_fb_ctrl_t fb;
    migry_fb_init(&fb, MIGRY_AUDIO_OUT_TARGET_FRAMES);
    assert(migry_fb_update(&fb, MIGRY_AUDIO_OUT_TARGET_FRAMES) == MIGRY_FB_NOMINAL_10_14);
    assert(migry_fb_update(&fb, MIGRY_AUDIO_OUT_TARGET_FRAMES + 48u) < MIGRY_FB_NOMINAL_10_14);
    migry_fb_init(&fb, MIGRY_AUDIO_OUT_TARGET_FRAMES);
    assert(migry_fb_update(&fb, MIGRY_AUDIO_OUT_TARGET_FRAMES - 48u) > MIGRY_FB_NOMINAL_10_14);

    /* Peak / clip meter */
    migry_meter_state_t ms;
    migry_meter_reset(&ms);
    migry_meter_update_in(&ms, MIGRY_S24_MAX, 0, 0);
    migry_meter_update_out(&ms, 0, -MIGRY_S24_MAX);
    migry_audio_meters_t snap;
    migry_meter_snapshot(&ms, &snap, true);
    assert(snap.in_lvl[0] == 255u && snap.in_lvl[1] == 0u);
    assert((snap.clip_mask & MIGRY_CLIP_BIT_IN1) != 0u);
    assert((snap.clip_mask & MIGRY_CLIP_BIT_OUT_R) != 0u);

    printf("[PASS] Audio S24_3LE pack/unpack, 10.14 feedback & peak/clip meters\n");
}

static void test_cobs_uart_and_watchdog(void) {
    /* CRC8-SMBUS standard check value ("123456789" -> 0xF4) */
    const uint8_t vec[] = "123456789";
    assert(migry_crc8(vec, 9u) == 0xF4u);

    /* Round-trip STATE_SYNC through framing + byte-by-byte UART parser */
    migry_state_sync_t tx_sync;
    memset(&tx_sync, 0, sizeof(tx_sync));
    tx_sync.seq      = 7u;
    tx_sync.patch_id = 3u;
    tx_sync.sw_mask  = 0x55u;
    tx_sync.pad_mask = MIGRY_PAD_CH1_MASK | MIGRY_PAD_CH3_MASK;
    tx_sync.relay    = MIGRY_RELAY_EFFECT_ON | MIGRY_RELAY_XSMT_UNMUTE;
    tx_sync.ips_page = MIGRY_IPS_PAGE_PLAY;
    tx_sync.led_mode = MIGRY_LED_MODE_VU_METER;
    memcpy(tx_sync.name, "MIGRY CLEAN 01  ", MIGRY_PATCH_NAME_LEN);

    uint8_t frame[64];
    size_t flen = migry_frame_encode(MIGRY_MSG_STATE_SYNC, &tx_sync, sizeof(tx_sync),
                                     frame, sizeof(frame));
    assert(flen > 0u && frame[flen - 1u] == 0x00u);

    migry_uart_ctx_t ctx;
    migry_uart_ctx_init(&ctx, MIGRY_WATCHDOG_TIMEOUT_MS);
    uint8_t msg_id = 0u;
    bool got = false;
    for (size_t i = 0; i < flen; ++i) {
        if (migry_uart_feed_byte(&ctx, frame[i], 1000u, &msg_id)) {
            got = true;
        }
    }
    assert(got && msg_id == MIGRY_MSG_STATE_SYNC);
    assert(ctx.pi_link_alive);
    assert(ctx.last_state_sync.patch_id == 3u);
    assert(memcmp(ctx.last_state_sync.name, tx_sync.name, MIGRY_PATCH_NAME_LEN) == 0);

    /* Watchdog timeout after 3000 ms silence */
    assert(migry_uart_watchdog_check(&ctx, 3500u) == true);
    assert(migry_uart_watchdog_check(&ctx, 4001u) == false);
    assert(!ctx.pi_link_alive);

    printf("[PASS] COBS UART framing, CRC8-SMBUS & Pi heartbeat watchdog\n");
}

static void test_mcp23017_and_leds_and_ips(void) {
    /* MCP23017 Rev.D bit mapping: active-low inputs SW1 (GPA0) & REC (GPB1) */
    uint16_t mask = migry_mcp_decode_inputs((uint8_t)~(1u << 0), (uint8_t)~(1u << 1));
    assert((mask & (1u << MIGRY_KEY_SW1)) != 0u);
    assert((mask & (1u << MIGRY_KEY_REC)) != 0u);
    assert((mask & (1u << MIGRY_KEY_SW8)) == 0u);

    /* Outputs encode: PAD1=GPA7, PAD2=GPB2, PAD3=GPB3, RELAY=GPB4, XSMT=GPB5 */
    migry_mcp_outputs_t out = { .pad1 = true, .pad2 = false, .pad3 = true,
                                .relay = true, .xsmt = true };
    uint8_t olata = 0u, olatb = 0u;
    migry_mcp_encode_outputs(&out, &olata, &olatb);
    assert(olata == MIGRY_MCP_GPA_PAD1_MASK);
    assert(olatb == (MIGRY_MCP_GPB_PAD3_MASK | MIGRY_MCP_GPB_RELAY_MASK | MIGRY_MCP_GPB_XSMT_MASK));

    /* 20 ms debounce + 600 ms long-press */
    migry_debounce_t db;
    migry_debounce_init(&db);
    migry_key_evt_t ev[4];
    assert(migry_debounce_update(&db, 0u, 0u, ev, 4u) == 0u);
    assert(migry_debounce_update(&db, (1u << MIGRY_KEY_SW1), 10u, ev, 4u) == 0u);
    assert(migry_debounce_update(&db, (1u << MIGRY_KEY_SW1), 30u, ev, 4u) == 1u);
    assert(ev[0].key_id == MIGRY_KEY_SW1 && ev[0].event_type == MIGRY_EVT_PRESS);
    assert(migry_debounce_update(&db, (1u << MIGRY_KEY_SW1), 630u, ev, 4u) == 1u);
    assert(ev[0].event_type == MIGRY_EVT_LONG_PRESS);

    /* LED strip brightness cap (255 -> 128) & GRB packing */
    migry_led_strip_t strip;
    migry_led_strip_init(&strip, 255u);
    assert(strip.brightness == MIGRY_LED_MAX_BRIGHTNESS);
    migry_led_strip_set_rgb(&strip, 0u, 255u, 0u, 0u); /* Red -> 0x0000RR00 in GRB */
    assert(((strip.pixels[0] >> 16) & 0xFFu) == 0u);   /* G == 0 */
    assert(((strip.pixels[0] >> 8)  & 0xFFu) > 0u);    /* R > 0 */
    assert((strip.pixels[0] & 0xFFu) == 0u);           /* B == 0 */

    /* IPS MIDI note formatter */
    char note[4];
    migry_ips_note_name(69u, note);
    assert(strcmp(note, "A4") == 0);
    migry_ips_note_name(MIGRY_TUNER_NOTE_NONE, note);
    assert(strcmp(note, "---") == 0);

    printf("[PASS] MCP23017 mapping/debounce, 37-LED brightness cap & IPS helpers\n");
}

int main(void) {
    test_uac1_descriptors();
    test_audio_pack_unpack_and_feedback();
    test_cobs_uart_and_watchdog();
    test_mcp23017_and_leds_and_ips();
    printf("ALL RP2040 MAIN FIRMWARE HOST TESTS PASSED.\n");
    return 0;
}
