/*
 * migry v6.0 - RP2040-Zero Main Firmware
 * I2S Slave + UAC1 3in/2out Audio Engine Implementation (i2s_audio.c)
 *
 * Pure C11 core (ring buffers, S24_3LE pack/unpack, 10.14 async feedback PI
 * controller, atomic peak/clip meters) is always compiled and unit-tested
 * on host Linux with -DMIGRY_HOST_TEST.
 *
 * RP2040 hardware integration (#ifndef MIGRY_HOST_TEST):
 *   - PIO0 SM0 (DIN1 GP5), SM1 (DIN2 GP6), SM2 (DOUT GP7) clocked by
 *     Board 1 PCM1808 #1 Master (BCK=GP3, LRCK=GP4).
 *   - 6 DMA channels (3 chained ping-pong pairs, 48 frames = 1 ms per half):
 *       RX1_A <-> RX1_B, RX2_A <-> RX2_B, TX_A <-> TX_B.
 *   - TinyUSB UAC1 callbacks:
 *       tud_audio_rx_done_pre_read_cb, tud_audio_tx_done_pre_load_cb,
 *       tud_audio_feedback_params_cb, tud_audio_set_itf_cb,
 *       tud_audio_set_itf_close_ep_cb, tud_audio_set/get_req_{ep,entity}_cb.
 */

#include "i2s_audio.h"

#include <string.h>

#ifndef MIGRY_HOST_TEST
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "tusb.h"
#include "usb_descriptors.h"
#include "i2s_slave.pio.h"
#endif

//--------------------------------------------------------------------+
// Internal Helpers
//--------------------------------------------------------------------+
static inline uint32_t abs_s24(int32_t s) {
    if (s < 0) {
        // Avoid UB on INT32_MIN; s is in [-8388608, +8388607]
        return (uint32_t)(-(int64_t)s);
    }
    return (uint32_t)s;
}

#ifndef MIGRY_HOST_TEST
/* Cortex-M0+ (ARMv6-M) lacks LDREX/STREX; use RP2040 hardware spinlock for
 * cross-core meter peak/clip RMW so builds work on Pico SDK v1.5.1 and v2.x
 * without requiring libatomic (__atomic_compare_exchange_4 / __atomic_exchange_4). */
static spin_lock_t *g_meter_lock = NULL;

static inline uint32_t meter_lock_acquire(void) {
    return (g_meter_lock != NULL) ? spin_lock_blocking(g_meter_lock) : 0U;
}

static inline void meter_lock_release(uint32_t irq_state) {
    if (g_meter_lock != NULL) {
        spin_unlock(g_meter_lock, irq_state);
    }
}

/* Single-writer counter increment (LDR + ADDS + STR; zero libatomic call) */
static inline void atomic_inc_single_writer(_Atomic uint32_t *counter) {
    uint32_t v = atomic_load_explicit(counter, memory_order_relaxed);
    atomic_store_explicit(counter, v + 1U, memory_order_relaxed);
}
#else
static inline void atomic_update_max(_Atomic uint32_t *target, uint32_t val) {
    uint32_t cur = atomic_load_explicit(target, memory_order_relaxed);
    while (val > cur) {
        if (atomic_compare_exchange_weak_explicit(
                target, &cur, val, memory_order_relaxed, memory_order_relaxed)) {
            break;
        }
    }
}
#endif

//--------------------------------------------------------------------+
// 24-bit PIO Word & S24_3LE Pack / Unpack
//--------------------------------------------------------------------+
int32_t migry_s24_from_pio_rx(uint32_t raw24) {
    // PIO RX shifts 24 bits MSB-first into bits [23:0]; sign-extend bit 23
    uint32_t u = raw24 & 0x00FFFFFFU;
    if (u & 0x00800000U) {
        u |= 0xFF000000U;
    }
    return (int32_t)u;
}

uint32_t migry_s24_to_pio_tx(int32_t sample) {
    // Clamp to signed 24-bit range and left-justify into bits [31:8]
    if (sample > MIGRY_S24_MAX) {
        sample = MIGRY_S24_MAX;
    } else if (sample < MIGRY_S24_MIN) {
        sample = MIGRY_S24_MIN;
    }
    return ((uint32_t)sample & 0x00FFFFFFU) << 8;
}

void migry_pack_s24_3le(uint8_t *dst, int32_t sample) {
    uint32_t u = (uint32_t)sample;
    dst[0] = (uint8_t)(u & 0xFFU);
    dst[1] = (uint8_t)((u >> 8) & 0xFFU);
    dst[2] = (uint8_t)((u >> 16) & 0xFFU);
}

int32_t migry_unpack_s24_3le(const uint8_t *src) {
    uint32_t u = ((uint32_t)src[0]) |
                 ((uint32_t)src[1] << 8) |
                 ((uint32_t)src[2] << 16);
    if (u & 0x00800000U) {
        u |= 0xFF000000U;
    }
    return (int32_t)u;
}

void migry_audio_pack_3in_frames(uint8_t *dst_s24_3le,
                                 const uint32_t *din1_lr,
                                 const uint32_t *din2_lr,
                                 uint32_t num_frames,
                                 bool mute) {
    if (mute) {
        memset(dst_s24_3le, 0, (size_t)num_frames * MIGRY_IN_FRAME_BYTES);
        return;
    }

    uint8_t *p = dst_s24_3le;
    for (uint32_t f = 0; f < num_frames; ++f) {
        int32_t ch1 = migry_s24_from_pio_rx(din1_lr[2U * f + 0U]);
        int32_t ch2 = migry_s24_from_pio_rx(din1_lr[2U * f + 1U]);
        int32_t ch3 = migry_s24_from_pio_rx(din2_lr[2U * f + 0U]);
        // din2_lr[2*f + 1] is PCM1808 #2 VINR (terminated to VREF_2V5) -> discarded

        migry_pack_s24_3le(p, ch1); p += 3;
        migry_pack_s24_3le(p, ch2); p += 3;
        migry_pack_s24_3le(p, ch3); p += 3;
    }
}

void migry_audio_unpack_2out_frames(uint32_t *dst_pio_lr,
                                    const uint8_t *src_s24_3le,
                                    uint32_t num_frames,
                                    bool mute) {
    if (mute) {
        memset(dst_pio_lr, 0, (size_t)num_frames * 2U * sizeof(uint32_t));
        return;
    }

    const uint8_t *p = src_s24_3le;
    for (uint32_t f = 0; f < num_frames; ++f) {
        int32_t l = migry_unpack_s24_3le(p); p += 3;
        int32_t r = migry_unpack_s24_3le(p); p += 3;
        dst_pio_lr[2U * f + 0U] = migry_s24_to_pio_tx(l);
        dst_pio_lr[2U * f + 1U] = migry_s24_to_pio_tx(r);
    }
}

//--------------------------------------------------------------------+
// Lock-Free SPSC Ring Buffers (3ch IN and 2ch OUT)
//--------------------------------------------------------------------+
void migry_ring_3in_init(migry_ring_3in_t *r) {
    atomic_store_explicit(&r->head, 0U, memory_order_relaxed);
    atomic_store_explicit(&r->tail, 0U, memory_order_relaxed);
}

uint32_t migry_ring_3in_level(const migry_ring_3in_t *r) {
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    return h - t;
}

uint32_t migry_ring_3in_space(const migry_ring_3in_t *r) {
    return MIGRY_AUDIO_RING_FRAMES - migry_ring_3in_level(r);
}

uint32_t migry_ring_3in_push(migry_ring_3in_t *r, const migry_frame_3in_t *frames, uint32_t count) {
    uint32_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t avail = MIGRY_AUDIO_RING_FRAMES - (h - t);
    uint32_t n = (count < avail) ? count : avail;

    for (uint32_t i = 0; i < n; ++i) {
        r->buf[(h + i) & MIGRY_AUDIO_RING_MASK] = frames[i];
    }
    atomic_store_explicit(&r->head, h + n, memory_order_release);
    return n;
}

uint32_t migry_ring_3in_pop(migry_ring_3in_t *r, migry_frame_3in_t *frames, uint32_t count) {
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t avail = h - t;
    uint32_t n = (count < avail) ? count : avail;

    for (uint32_t i = 0; i < n; ++i) {
        frames[i] = r->buf[(t + i) & MIGRY_AUDIO_RING_MASK];
    }
    atomic_store_explicit(&r->tail, t + n, memory_order_release);
    return n;
}

void migry_ring_2out_init(migry_ring_2out_t *r) {
    atomic_store_explicit(&r->head, 0U, memory_order_relaxed);
    atomic_store_explicit(&r->tail, 0U, memory_order_relaxed);
}

uint32_t migry_ring_2out_level(const migry_ring_2out_t *r) {
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    return h - t;
}

uint32_t migry_ring_2out_space(const migry_ring_2out_t *r) {
    return MIGRY_AUDIO_RING_FRAMES - migry_ring_2out_level(r);
}

uint32_t migry_ring_2out_push(migry_ring_2out_t *r, const migry_frame_2out_t *frames, uint32_t count) {
    uint32_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t avail = MIGRY_AUDIO_RING_FRAMES - (h - t);
    uint32_t n = (count < avail) ? count : avail;

    for (uint32_t i = 0; i < n; ++i) {
        r->buf[(h + i) & MIGRY_AUDIO_RING_MASK] = frames[i];
    }
    atomic_store_explicit(&r->head, h + n, memory_order_release);
    return n;
}

uint32_t migry_ring_2out_pop(migry_ring_2out_t *r, migry_frame_2out_t *frames, uint32_t count) {
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t avail = h - t;
    uint32_t n = (count < avail) ? count : avail;

    for (uint32_t i = 0; i < n; ++i) {
        frames[i] = r->buf[(t + i) & MIGRY_AUDIO_RING_MASK];
    }
    atomic_store_explicit(&r->tail, t + n, memory_order_release);
    return n;
}

//--------------------------------------------------------------------+
// 10.14 Asynchronous Feedback PI Controller
//--------------------------------------------------------------------+
#define FB_KP_10_14_PER_FRAME   32      // ~0.00195 samples/ms per frame error
#define FB_KI_SCALE_SHIFT       4       // Integrator divided by 16
#define FB_INTEGRATOR_LIMIT     32768   // Clamped to +/- 2048 in 10.14 (+/- 0.125 smp/ms)

void migry_fb_init(migry_fb_ctrl_t *fb, uint32_t target_frames) {
    fb->target_frames = target_frames;
    fb->integrator    = 0;
    fb->last_fb_10_14 = MIGRY_FB_NOMINAL_10_14;
}

uint32_t migry_fb_update(migry_fb_ctrl_t *fb, uint32_t current_fill_frames) {
    // Positive error = buffer low (need host to send faster -> higher feedback)
    // Negative error = buffer high (need host to send slower -> lower feedback)
    int32_t error = (int32_t)fb->target_frames - (int32_t)current_fill_frames;

    fb->integrator += error;
    if (fb->integrator > FB_INTEGRATOR_LIMIT) {
        fb->integrator = FB_INTEGRATOR_LIMIT;
    } else if (fb->integrator < -FB_INTEGRATOR_LIMIT) {
        fb->integrator = -FB_INTEGRATOR_LIMIT;
    }

    int32_t delta = (error * FB_KP_10_14_PER_FRAME) + (fb->integrator >> FB_KI_SCALE_SHIFT);
    int32_t fb_val = (int32_t)MIGRY_FB_NOMINAL_10_14 + delta;

    if (fb_val < (int32_t)MIGRY_FB_MIN_10_14) {
        fb_val = (int32_t)MIGRY_FB_MIN_10_14;
    } else if (fb_val > (int32_t)MIGRY_FB_MAX_10_14) {
        fb_val = (int32_t)MIGRY_FB_MAX_10_14;
    }

    fb->last_fb_10_14 = (uint32_t)fb_val;
    return fb->last_fb_10_14;
}

uint32_t migry_fb_10_14_to_16_16(uint32_t fb_10_14) {
    return fb_10_14 << 2;
}

//--------------------------------------------------------------------+
// Peak & Clip Meter Engine (Integer dBFS Map, Lock-Free Atomic)
//--------------------------------------------------------------------+
uint8_t migry_peak_to_u8_lvl(uint32_t peak_abs) {
    // Linearly map [-96 dBFS .. 0 dBFS] -> [0 .. 255] per PROTOCOL.md §3.2
    if (peak_abs == 0U) {
        return 0U;
    }
    if (peak_abs >= (uint32_t)MIGRY_S24_MAX) {
        return 255U;
    }

    // Fast integer log2(peak_abs) in Q4 fixed-point (4 fractional bits)
    uint32_t msb = 31U - (uint32_t)__builtin_clz(peak_abs);  // 0..22
    uint32_t frac = 0U;
    if (msb >= 4U) {
        frac = (peak_abs >> (msb - 4U)) & 0x0FU;
    } else {
        frac = (peak_abs << (4U - msb)) & 0x0FU;
    }
    uint32_t log2_q4 = (msb << 4) + frac;  // 0 .. 367 (full scale = 23 * 16 = 368)

    // 20*log10(peak/2^23) = 6.0206 * (log2(peak) - 23)
    // -96 dBFS corresponds to log2(peak) = 23 - 96/6.0206 = 7.0548 -> Q4 = 113
    const uint32_t floor_q4 = 113U;
    const uint32_t fs_q4    = 368U;  // 23 << 4
    if (log2_q4 <= floor_q4) {
        return 0U;
    }
    uint32_t lvl = ((log2_q4 - floor_q4) * 255U) / (fs_q4 - floor_q4);
    return (lvl > 255U) ? 255U : (uint8_t)lvl;
}

void migry_meter_reset(migry_meter_state_t *m) {
    for (uint32_t i = 0; i < MIGRY_IN_CHANNELS; ++i) {
        atomic_store_explicit(&m->in_peak_abs[i], 0U, memory_order_relaxed);
    }
    for (uint32_t i = 0; i < MIGRY_OUT_CHANNELS; ++i) {
        atomic_store_explicit(&m->out_peak_abs[i], 0U, memory_order_relaxed);
    }
    atomic_store_explicit(&m->clip_mask, 0U, memory_order_relaxed);
}

void migry_meter_update_in(migry_meter_state_t *m, int32_t ch1, int32_t ch2, int32_t ch3) {
    uint32_t a1 = abs_s24(ch1);
    uint32_t a2 = abs_s24(ch2);
    uint32_t a3 = abs_s24(ch3);

    uint32_t clip = 0U;
    if (a1 >= MIGRY_CLIP_THRESHOLD_24BIT) clip |= MIGRY_CLIP_BIT_IN1;
    if (a2 >= MIGRY_CLIP_THRESHOLD_24BIT) clip |= MIGRY_CLIP_BIT_IN2;
    if (a3 >= MIGRY_CLIP_THRESHOLD_24BIT) clip |= MIGRY_CLIP_BIT_IN3;

#ifndef MIGRY_HOST_TEST
    uint32_t irq = meter_lock_acquire();
    uint32_t c0 = atomic_load_explicit(&m->in_peak_abs[0], memory_order_relaxed);
    uint32_t c1 = atomic_load_explicit(&m->in_peak_abs[1], memory_order_relaxed);
    uint32_t c2 = atomic_load_explicit(&m->in_peak_abs[2], memory_order_relaxed);
    if (a1 > c0) atomic_store_explicit(&m->in_peak_abs[0], a1, memory_order_relaxed);
    if (a2 > c1) atomic_store_explicit(&m->in_peak_abs[1], a2, memory_order_relaxed);
    if (a3 > c2) atomic_store_explicit(&m->in_peak_abs[2], a3, memory_order_relaxed);
    if (clip != 0U) {
        uint32_t cm = atomic_load_explicit(&m->clip_mask, memory_order_relaxed);
        atomic_store_explicit(&m->clip_mask, cm | clip, memory_order_relaxed);
    }
    meter_lock_release(irq);
#else
    atomic_update_max(&m->in_peak_abs[0], a1);
    atomic_update_max(&m->in_peak_abs[1], a2);
    atomic_update_max(&m->in_peak_abs[2], a3);
    if (clip != 0U) {
        atomic_fetch_or_explicit(&m->clip_mask, clip, memory_order_relaxed);
    }
#endif
}

void migry_meter_update_out(migry_meter_state_t *m, int32_t out_l, int32_t out_r) {
    uint32_t al = abs_s24(out_l);
    uint32_t ar = abs_s24(out_r);

    uint32_t clip = 0U;
    if (al >= MIGRY_CLIP_THRESHOLD_24BIT) clip |= MIGRY_CLIP_BIT_OUT_L;
    if (ar >= MIGRY_CLIP_THRESHOLD_24BIT) clip |= MIGRY_CLIP_BIT_OUT_R;

#ifndef MIGRY_HOST_TEST
    uint32_t irq = meter_lock_acquire();
    uint32_t cl = atomic_load_explicit(&m->out_peak_abs[0], memory_order_relaxed);
    uint32_t cr = atomic_load_explicit(&m->out_peak_abs[1], memory_order_relaxed);
    if (al > cl) atomic_store_explicit(&m->out_peak_abs[0], al, memory_order_relaxed);
    if (ar > cr) atomic_store_explicit(&m->out_peak_abs[1], ar, memory_order_relaxed);
    if (clip != 0U) {
        uint32_t cm = atomic_load_explicit(&m->clip_mask, memory_order_relaxed);
        atomic_store_explicit(&m->clip_mask, cm | clip, memory_order_relaxed);
    }
    meter_lock_release(irq);
#else
    atomic_update_max(&m->out_peak_abs[0], al);
    atomic_update_max(&m->out_peak_abs[1], ar);
    if (clip != 0U) {
        atomic_fetch_or_explicit(&m->clip_mask, clip, memory_order_relaxed);
    }
#endif
}

void migry_meter_snapshot(migry_meter_state_t *m, migry_audio_meters_t *out, bool reset_peaks) {
#ifndef MIGRY_HOST_TEST
    uint32_t irq = meter_lock_acquire();
    for (uint32_t i = 0; i < MIGRY_IN_CHANNELS; ++i) {
        uint32_t p = atomic_load_explicit(&m->in_peak_abs[i], memory_order_relaxed);
        if (reset_peaks) {
            atomic_store_explicit(&m->in_peak_abs[i], 0U, memory_order_relaxed);
        }
        out->in_peak_abs[i] = p;
    }
    for (uint32_t i = 0; i < MIGRY_OUT_CHANNELS; ++i) {
        uint32_t p = atomic_load_explicit(&m->out_peak_abs[i], memory_order_relaxed);
        if (reset_peaks) {
            atomic_store_explicit(&m->out_peak_abs[i], 0U, memory_order_relaxed);
        }
        out->out_peak_abs[i] = p;
    }
    uint32_t cm = atomic_load_explicit(&m->clip_mask, memory_order_relaxed);
    if (reset_peaks) {
        atomic_store_explicit(&m->clip_mask, 0U, memory_order_relaxed);
    }
    meter_lock_release(irq);

    for (uint32_t i = 0; i < MIGRY_IN_CHANNELS; ++i) {
        out->in_lvl[i] = migry_peak_to_u8_lvl(out->in_peak_abs[i]);
    }
    for (uint32_t i = 0; i < MIGRY_OUT_CHANNELS; ++i) {
        out->out_lvl[i] = migry_peak_to_u8_lvl(out->out_peak_abs[i]);
    }
    out->clip_mask = (uint8_t)(cm & 0x1FU);
#else
    for (uint32_t i = 0; i < MIGRY_IN_CHANNELS; ++i) {
        uint32_t p = reset_peaks
            ? atomic_exchange_explicit(&m->in_peak_abs[i], 0U, memory_order_acq_rel)
            : atomic_load_explicit(&m->in_peak_abs[i], memory_order_acquire);
        out->in_peak_abs[i] = p;
        out->in_lvl[i]      = migry_peak_to_u8_lvl(p);
    }
    for (uint32_t i = 0; i < MIGRY_OUT_CHANNELS; ++i) {
        uint32_t p = reset_peaks
            ? atomic_exchange_explicit(&m->out_peak_abs[i], 0U, memory_order_acq_rel)
            : atomic_load_explicit(&m->out_peak_abs[i], memory_order_acquire);
        out->out_peak_abs[i] = p;
        out->out_lvl[i]      = migry_peak_to_u8_lvl(p);
    }
    uint32_t cm = reset_peaks
        ? atomic_exchange_explicit(&m->clip_mask, 0U, memory_order_acq_rel)
        : atomic_load_explicit(&m->clip_mask, memory_order_acquire);
    out->clip_mask = (uint8_t)(cm & 0x1FU);
#endif
}

//--------------------------------------------------------------------+
// RP2040 Hardware Engine (PIO0 + DMA Ping-Pong + TinyUSB UAC1)
//--------------------------------------------------------------------+
#ifndef MIGRY_HOST_TEST

// Global audio engine state
static migry_ring_3in_t    g_ring_in;
static migry_ring_2out_t   g_ring_out;
static migry_fb_ctrl_t     g_fb_ctrl;
static migry_meter_state_t g_meters;

// DMA ping-pong double buffers (2 halves x 96 stereo words = 48 frames/half = 1 ms)
static uint32_t g_dma_rx1_buf[2][MIGRY_AUDIO_DMA_WORDS] __attribute__((aligned(4)));
static uint32_t g_dma_rx2_buf[2][MIGRY_AUDIO_DMA_WORDS] __attribute__((aligned(4)));
static uint32_t g_dma_tx_buf[2][MIGRY_AUDIO_DMA_WORDS]  __attribute__((aligned(4)));

// USB packet scratch buffers (1 ms nominal + 1 frame drift margin)
static uint8_t  g_usb_tx_pkt[MIGRY_AUDIO_EP_SZ_IN]  __attribute__((aligned(4)));
static uint8_t  g_usb_rx_pkt[MIGRY_AUDIO_EP_SZ_OUT] __attribute__((aligned(4)));

// DMA channel handles (3 ping-pong pairs = 6 channels)
static int g_dma_rx1_ch[2] = { -1, -1 };
static int g_dma_rx2_ch[2] = { -1, -1 };
static int g_dma_tx_ch[2]  = { -1, -1 };

// Runtime status & control flags
static _Atomic bool     g_soft_mute        = false;
static _Atomic bool     g_usb_in_active    = false;
static _Atomic bool     g_usb_out_active   = false;
static _Atomic uint32_t g_i2s_dma_irq_cnt  = 0;
static _Atomic uint32_t g_rx_overruns      = 0;
static _Atomic uint32_t g_rx_underruns     = 0;
static _Atomic uint32_t g_tx_overruns      = 0;
static _Atomic uint32_t g_tx_underruns     = 0;
static _Atomic uint32_t g_last_fb_10_14    = MIGRY_FB_NOMINAL_10_14;

static volatile uint32_t g_current_rate    = MIGRY_SAMPLE_RATE;
static volatile uint8_t  g_spk_mute        = 0;
static volatile int16_t  g_spk_vol         = 0;   // 0 dB (1/256 dB units)
static volatile uint8_t  g_mic_mute        = 0;
static uint64_t          g_last_lock_us    = 0;
static uint32_t          g_last_irq_seen   = 0;
static _Atomic bool      g_i2s_locked      = false;

// Process one completed 48-frame RX half-buffer (DIN1 + DIN2 -> 3ch IN ring)
static void __isr handle_rx_half_complete(uint32_t half) {
    const uint32_t *d1 = g_dma_rx1_buf[half];
    const uint32_t *d2 = g_dma_rx2_buf[half];

    migry_frame_3in_t tmp[MIGRY_AUDIO_DMA_FRAMES];
    for (uint32_t f = 0; f < MIGRY_AUDIO_DMA_FRAMES; ++f) {
        int32_t ch1 = migry_s24_from_pio_rx(d1[2U * f + 0U]);
        int32_t ch2 = migry_s24_from_pio_rx(d1[2U * f + 1U]);
        int32_t ch3 = migry_s24_from_pio_rx(d2[2U * f + 0U]);
        // d2[2*f + 1] is VREF_2V5 dummy channel -> discarded
        tmp[f].ch[0] = ch1;
        tmp[f].ch[1] = ch2;
        tmp[f].ch[2] = ch3;
        migry_meter_update_in(&g_meters, ch1, ch2, ch3);
    }

    if (atomic_load_explicit(&g_usb_in_active, memory_order_relaxed)) {
        uint32_t pushed = migry_ring_3in_push(&g_ring_in, tmp, MIGRY_AUDIO_DMA_FRAMES);
        if (pushed < MIGRY_AUDIO_DMA_FRAMES) {
            atomic_inc_single_writer(&g_rx_overruns);
        }
    }

    atomic_inc_single_writer(&g_i2s_dma_irq_cnt);
}

// Fill one completed 48-frame TX half-buffer (2ch OUT ring -> DOUT DMA)
static void __isr handle_tx_half_complete(uint32_t half) {
    uint32_t *dst = g_dma_tx_buf[half];
    bool muted = atomic_load_explicit(&g_soft_mute, memory_order_relaxed) ||
                 (g_spk_mute != 0U) ||
                 !atomic_load_explicit(&g_usb_out_active, memory_order_relaxed);

    if (muted) {
        memset(dst, 0, sizeof(g_dma_tx_buf[half]));
        return;
    }

    migry_frame_2out_t tmp[MIGRY_AUDIO_DMA_FRAMES];
    uint32_t popped = migry_ring_2out_pop(&g_ring_out, tmp, MIGRY_AUDIO_DMA_FRAMES);
    if (popped < MIGRY_AUDIO_DMA_FRAMES) {
        atomic_inc_single_writer(&g_tx_underruns);
    }

    for (uint32_t f = 0; f < popped; ++f) {
        int32_t l = tmp[f].ch[0];
        int32_t r = tmp[f].ch[1];
        dst[2U * f + 0U] = migry_s24_to_pio_tx(l);
        dst[2U * f + 1U] = migry_s24_to_pio_tx(r);
        migry_meter_update_out(&g_meters, l, r);
    }
    // Zero any remaining frames on underrun to prevent stale-buffer noise
    for (uint32_t f = popped; f < MIGRY_AUDIO_DMA_FRAMES; ++f) {
        dst[2U * f + 0U] = 0U;
        dst[2U * f + 1U] = 0U;
    }
}

static void __isr i2s_dma_irq0_handler(void) {
    uint32_t status = dma_hw->ints0;

    // RX1 and RX2 run locked to the same BCK/LRCK; re-arm both halves when RX1 completes
    for (uint32_t h = 0; h < 2U; ++h) {
        uint32_t rx1_mask = 1U << (uint32_t)g_dma_rx1_ch[h];
        if (status & rx1_mask) {
            dma_hw->ints0 = rx1_mask;
            // Re-arm write addresses for next chained turn (partner channel is active now)
            dma_channel_set_write_addr((uint)g_dma_rx1_ch[h], g_dma_rx1_buf[h], false);
            dma_channel_set_write_addr((uint)g_dma_rx2_ch[h], g_dma_rx2_buf[h], false);
            handle_rx_half_complete(h);
        }

        uint32_t tx_mask = 1U << (uint32_t)g_dma_tx_ch[h];
        if (status & tx_mask) {
            dma_hw->ints0 = tx_mask;
            handle_tx_half_complete(h);
            dma_channel_set_read_addr((uint)g_dma_tx_ch[h], g_dma_tx_buf[h], false);
        }
    }
}

static void i2s_setup_pio_and_dma(void) {
    PIO pio = pio0;

    // 1) Configure shared external clock pins (GP3=BCK, GP4=LRCK)
    i2s_slave_init_clocks(MIGRY_PIN_I2S_BCK, MIGRY_PIN_I2S_LRCK);

    // 2) Load RX (14 insns) and TX (16 insns) into PIO0 (30 / 32 total)
    uint rx_offset = pio_add_program(pio, &i2s_slave_rx_program);
    uint tx_offset = pio_add_program(pio, &i2s_slave_tx_program);

    i2s_slave_rx_program_init(pio, MIGRY_PIO_I2S_SM_RX1, rx_offset, MIGRY_PIN_I2S_DIN1);
    i2s_slave_rx_program_init(pio, MIGRY_PIO_I2S_SM_RX2, rx_offset, MIGRY_PIN_I2S_DIN2);
    i2s_slave_tx_program_init(pio, MIGRY_PIO_I2S_SM_TX,  tx_offset, MIGRY_PIN_I2S_DOUT);

    // 3) Zero all DMA ping-pong buffers before enabling
    memset(g_dma_rx1_buf, 0, sizeof(g_dma_rx1_buf));
    memset(g_dma_rx2_buf, 0, sizeof(g_dma_rx2_buf));
    memset(g_dma_tx_buf,  0, sizeof(g_dma_tx_buf));

    // 4) Claim 6 DMA channels (3 chained ping-pong pairs)
    for (uint32_t h = 0; h < 2U; ++h) {
        g_dma_rx1_ch[h] = dma_claim_unused_channel(true);
        g_dma_rx2_ch[h] = dma_claim_unused_channel(true);
        g_dma_tx_ch[h]  = dma_claim_unused_channel(true);
    }

    // Configure RX1 & RX2 ping-pong pairs (PIO0 RX FIFO -> RAM)
    for (uint32_t h = 0; h < 2U; ++h) {
        uint32_t other = h ^ 1U;

        dma_channel_config c1 = dma_channel_get_default_config((uint)g_dma_rx1_ch[h]);
        channel_config_set_transfer_data_size(&c1, DMA_SIZE_32);
        channel_config_set_read_increment(&c1, false);
        channel_config_set_write_increment(&c1, true);
        channel_config_set_dreq(&c1, pio_get_dreq(pio, MIGRY_PIO_I2S_SM_RX1, false));
        channel_config_set_chain_to(&c1, (uint)g_dma_rx1_ch[other]);
        dma_channel_configure((uint)g_dma_rx1_ch[h], &c1,
                              g_dma_rx1_buf[h],
                              &pio->rxf[MIGRY_PIO_I2S_SM_RX1],
                              MIGRY_AUDIO_DMA_WORDS,
                              false);

        dma_channel_config c2 = dma_channel_get_default_config((uint)g_dma_rx2_ch[h]);
        channel_config_set_transfer_data_size(&c2, DMA_SIZE_32);
        channel_config_set_read_increment(&c2, false);
        channel_config_set_write_increment(&c2, true);
        channel_config_set_dreq(&c2, pio_get_dreq(pio, MIGRY_PIO_I2S_SM_RX2, false));
        channel_config_set_chain_to(&c2, (uint)g_dma_rx2_ch[other]);
        dma_channel_configure((uint)g_dma_rx2_ch[h], &c2,
                              g_dma_rx2_buf[h],
                              &pio->rxf[MIGRY_PIO_I2S_SM_RX2],
                              MIGRY_AUDIO_DMA_WORDS,
                              false);

        dma_channel_config ct = dma_channel_get_default_config((uint)g_dma_tx_ch[h]);
        channel_config_set_transfer_data_size(&ct, DMA_SIZE_32);
        channel_config_set_read_increment(&ct, true);
        channel_config_set_write_increment(&ct, false);
        channel_config_set_dreq(&ct, pio_get_dreq(pio, MIGRY_PIO_I2S_SM_TX, true));
        channel_config_set_chain_to(&ct, (uint)g_dma_tx_ch[other]);
        dma_channel_configure((uint)g_dma_tx_ch[h], &ct,
                              &pio->txf[MIGRY_PIO_I2S_SM_TX],
                              g_dma_tx_buf[h],
                              MIGRY_AUDIO_DMA_WORDS,
                              false);
    }

    // 5) Enable DMA_IRQ_0 for RX1[0..1] and TX[0..1]
    uint32_t irq_mask = (1U << (uint32_t)g_dma_rx1_ch[0]) |
                        (1U << (uint32_t)g_dma_rx1_ch[1]) |
                        (1U << (uint32_t)g_dma_tx_ch[0])  |
                        (1U << (uint32_t)g_dma_tx_ch[1]);
    dma_irqn_set_channel_mask_enabled(0, irq_mask, true);
    irq_set_exclusive_handler(DMA_IRQ_0, i2s_dma_irq0_handler);
    irq_set_priority(DMA_IRQ_0, PICO_HIGHEST_IRQ_PRIORITY);
    irq_set_enabled(DMA_IRQ_0, true);

    // 6) Start half-0 DMAs first, then enable all 3 PIO0 state machines in sync
    dma_start_channel_mask((1U << (uint32_t)g_dma_rx1_ch[0]) |
                           (1U << (uint32_t)g_dma_rx2_ch[0]) |
                           (1U << (uint32_t)g_dma_tx_ch[0]));

    uint32_t sm_mask = (1U << MIGRY_PIO_I2S_SM_RX1) |
                       (1U << MIGRY_PIO_I2S_SM_RX2) |
                       (1U << MIGRY_PIO_I2S_SM_TX);
    pio_enable_sm_mask_in_sync(pio, sm_mask);
}

//--------------------------------------------------------------------+
// TinyUSB UAC1 Callbacks
//--------------------------------------------------------------------+

// Initialize explicit feedback before host selects Alt 1 so the first
// feedback packet is 48.000 samples/ms (never 0x000000).
void tud_mount_cb(void) {
    migry_fb_init(&g_fb_ctrl, MIGRY_AUDIO_OUT_TARGET_FRAMES);
    tud_audio_fb_set(migry_fb_10_14_to_16_16(MIGRY_FB_NOMINAL_10_14));
}

void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf,
                                  audio_feedback_params_t *feedback_param) {
    (void)func_id;
    (void)alt_itf;
    // Manual explicit feedback via tud_audio_fb_set() driven by OUT ring fill
    feedback_param->method      = AUDIO_FEEDBACK_METHOD_DISABLED;
    feedback_param->sample_freq = g_current_rate;
}

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    (void)rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex);
    uint8_t const alt = tu_u16_low(p_request->wValue);

    if (itf == ITF_NUM_AUDIO_STREAMING_OUT) {
        bool active = (alt != 0U);
        if (active) {
            migry_ring_2out_init(&g_ring_out);
            migry_fb_init(&g_fb_ctrl, MIGRY_AUDIO_OUT_TARGET_FRAMES);
            atomic_store_explicit(&g_last_fb_10_14, MIGRY_FB_NOMINAL_10_14, memory_order_relaxed);
            tud_audio_fb_set(migry_fb_10_14_to_16_16(MIGRY_FB_NOMINAL_10_14));
        }
        atomic_store_explicit(&g_usb_out_active, active, memory_order_release);
    } else if (itf == ITF_NUM_AUDIO_STREAMING_IN) {
        bool active = (alt != 0U);
        if (active) {
            migry_ring_3in_init(&g_ring_in);
        }
        atomic_store_explicit(&g_usb_in_active, active, memory_order_release);
    }
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    (void)rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex);
    uint8_t const alt = tu_u16_low(p_request->wValue);

    if (itf == ITF_NUM_AUDIO_STREAMING_OUT && alt == 0U) {
        atomic_store_explicit(&g_usb_out_active, false, memory_order_release);
    } else if (itf == ITF_NUM_AUDIO_STREAMING_IN && alt == 0U) {
        atomic_store_explicit(&g_usb_in_active, false, memory_order_release);
    }
    return true;
}

// Called when a USB OUT packet has been received into TinyUSB SW FIFO
bool tud_audio_rx_done_pre_read_cb(uint8_t rhport, uint16_t n_bytes_received,
                                   uint8_t func_id, uint8_t ep_out, uint8_t cur_alt_setting) {
    (void)rhport;
    (void)func_id;
    (void)ep_out;
    (void)cur_alt_setting;

    if (n_bytes_received == 0U) {
        return true;
    }

    uint16_t to_read = (n_bytes_received > sizeof(g_usb_rx_pkt))
                           ? (uint16_t)sizeof(g_usb_rx_pkt)
                           : n_bytes_received;
    uint16_t n_read = tud_audio_read(g_usb_rx_pkt, to_read);
    uint32_t frames = (uint32_t)n_read / MIGRY_OUT_FRAME_BYTES;

    if (frames > 0U) {
        migry_frame_2out_t tmp[MIGRY_FRAMES_PER_MS + 2U];
        if (frames > (MIGRY_FRAMES_PER_MS + 2U)) {
            frames = MIGRY_FRAMES_PER_MS + 2U;
        }
        const uint8_t *p = g_usb_rx_pkt;
        for (uint32_t f = 0; f < frames; ++f) {
            tmp[f].ch[0] = migry_unpack_s24_3le(p); p += 3;
            tmp[f].ch[1] = migry_unpack_s24_3le(p); p += 3;
        }
        uint32_t pushed = migry_ring_2out_push(&g_ring_out, tmp, frames);
        if (pushed < frames) {
            atomic_inc_single_writer(&g_tx_overruns);
        }
    }

    // Update 10.14 explicit feedback from current OUT ring fill level
    uint32_t fill = migry_ring_2out_level(&g_ring_out);
    uint32_t fb_10_14 = migry_fb_update(&g_fb_ctrl, fill);
    atomic_store_explicit(&g_last_fb_10_14, fb_10_14, memory_order_relaxed);
    tud_audio_fb_set(migry_fb_10_14_to_16_16(fb_10_14));

    return true;
}

// Called right before TinyUSB loads the next USB IN packet from SW FIFO
bool tud_audio_tx_done_pre_load_cb(uint8_t rhport, uint8_t itf, uint8_t ep_in,
                                   uint8_t cur_alt_setting) {
    (void)rhport;
    (void)itf;
    (void)ep_in;
    (void)cur_alt_setting;

    if (!atomic_load_explicit(&g_usb_in_active, memory_order_acquire)) {
        return true;
    }

    uint32_t avail = migry_ring_3in_level(&g_ring_in);
    // Adaptive packet sizing (47, 48, or 49 frames) to follow external 12.288 MHz clock
    uint32_t n_frames = MIGRY_FRAMES_PER_MS;
    if (avail > (MIGRY_AUDIO_OUT_TARGET_FRAMES + MIGRY_FRAMES_PER_MS)) {
        n_frames = MIGRY_FRAMES_PER_MS + 1U;  // 49 frames (441 B max)
    } else if (avail < MIGRY_FRAMES_PER_MS) {
        n_frames = (avail > 0U) ? avail : MIGRY_FRAMES_PER_MS;
    }

    bool muted = atomic_load_explicit(&g_soft_mute, memory_order_relaxed) ||
                 (g_mic_mute != 0U);

    migry_frame_3in_t tmp[MIGRY_FRAMES_PER_MS + 1U];
    uint32_t popped = migry_ring_3in_pop(&g_ring_in, tmp, n_frames);
    if (popped < n_frames) {
        atomic_inc_single_writer(&g_rx_underruns);
    }

    if (muted) {
        memset(g_usb_tx_pkt, 0, (size_t)n_frames * MIGRY_IN_FRAME_BYTES);
    } else {
        uint8_t *p = g_usb_tx_pkt;
        for (uint32_t f = 0; f < popped; ++f) {
            migry_pack_s24_3le(p, tmp[f].ch[0]); p += 3;
            migry_pack_s24_3le(p, tmp[f].ch[1]); p += 3;
            migry_pack_s24_3le(p, tmp[f].ch[2]); p += 3;
        }
        if (popped < n_frames) {
            memset(p, 0, (size_t)(n_frames - popped) * MIGRY_IN_FRAME_BYTES);
        }
    }

    tud_audio_write(g_usb_tx_pkt, (uint16_t)(n_frames * MIGRY_IN_FRAME_BYTES));
    return true;
}

bool tud_audio_set_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff) {
    (void)rhport;
    uint8_t const ctrl_sel = tu_u16_high(p_request->wValue);

    if (ctrl_sel == UAC1_EP_CS_SAMPLING_FREQ && p_request->bRequest == UAC1_REQ_SET_CUR) {
        if (p_request->wLength >= 3U) {
            uint32_t req_rate = ((uint32_t)pBuff[0]) |
                                ((uint32_t)pBuff[1] << 8) |
                                ((uint32_t)pBuff[2] << 16);
            if (req_rate == MIGRY_SAMPLE_RATE) {
                g_current_rate = req_rate;
                return true;
            }
        }
        return false;
    }
    return false;
}

bool tud_audio_get_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    uint8_t const ctrl_sel = tu_u16_high(p_request->wValue);

    if (ctrl_sel == UAC1_EP_CS_SAMPLING_FREQ && p_request->bRequest == UAC1_REQ_GET_CUR) {
        uint8_t freq_buf[3] = {
            (uint8_t)(g_current_rate & 0xFFU),
            (uint8_t)((g_current_rate >> 8) & 0xFFU),
            (uint8_t)((g_current_rate >> 16) & 0xFFU),
        };
        return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, freq_buf, sizeof(freq_buf));
    }
    return false;
}

bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff) {
    (void)rhport;
    uint8_t const entity_id = tu_u16_high(p_request->wIndex);
    uint8_t const ctrl_sel  = tu_u16_high(p_request->wValue);

    if (entity_id == UAC1_ENTITY_SPK_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->wLength >= 1U) {
            g_spk_mute = pBuff[0];
            return true;
        }
        if (ctrl_sel == UAC1_FU_CS_VOLUME && p_request->wLength >= 2U) {
            g_spk_vol = (int16_t)((uint16_t)pBuff[0] | ((uint16_t)pBuff[1] << 8));
            return true;
        }
    } else if (entity_id == UAC1_ENTITY_MIC_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->wLength >= 1U) {
            g_mic_mute = pBuff[0];
            return true;
        }
    }
    return false;
}

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    uint8_t const entity_id = tu_u16_high(p_request->wIndex);
    uint8_t const ctrl_sel  = tu_u16_high(p_request->wValue);

    if (entity_id == UAC1_ENTITY_SPK_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->bRequest == UAC1_REQ_GET_CUR) {
            uint8_t m = g_spk_mute;
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &m, sizeof(m));
        }
        if (ctrl_sel == UAC1_FU_CS_VOLUME) {
            int16_t val = 0;
            switch (p_request->bRequest) {
                case UAC1_REQ_GET_CUR: val = g_spk_vol; break;
                case UAC1_REQ_GET_MIN: val = (int16_t)(-64 * 256); break;
                case UAC1_REQ_GET_MAX: val = (int16_t)(0);         break;
                case UAC1_REQ_GET_RES: val = (int16_t)(256);       break;
                default: return false;
            }
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &val, sizeof(val));
        }
    } else if (entity_id == UAC1_ENTITY_MIC_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->bRequest == UAC1_REQ_GET_CUR) {
            uint8_t m = g_mic_mute;
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &m, sizeof(m));
        }
    }
    return false;
}

//--------------------------------------------------------------------+
// Public Runtime Control & Telemetry API (RP2040)
//--------------------------------------------------------------------+
void migry_audio_init(void) {
    if (g_meter_lock == NULL) {
        int lock_num = spin_lock_claim_unused(true);
        g_meter_lock = spin_lock_instance((uint)lock_num);
    }
    migry_ring_3in_init(&g_ring_in);
    migry_ring_2out_init(&g_ring_out);
    migry_fb_init(&g_fb_ctrl, MIGRY_AUDIO_OUT_TARGET_FRAMES);
    migry_meter_reset(&g_meters);

    atomic_store_explicit(&g_soft_mute, false, memory_order_relaxed);
    atomic_store_explicit(&g_usb_in_active, false, memory_order_relaxed);
    atomic_store_explicit(&g_usb_out_active, false, memory_order_relaxed);
    atomic_store_explicit(&g_i2s_locked, false, memory_order_relaxed);
    g_last_lock_us  = time_us_64();
    g_last_irq_seen = 0U;

    i2s_setup_pio_and_dma();
}

void migry_audio_task(void) {
    // Check I2S clock lock watchdog every 50 ms (DMA fires at 1000 Hz when locked)
    uint64_t now_us = time_us_64();
    if ((now_us - g_last_lock_us) >= 50000ULL) {
        g_last_lock_us = now_us;
        uint32_t cur_irq = atomic_load_explicit(&g_i2s_dma_irq_cnt, memory_order_relaxed);
        bool locked = (cur_irq != g_last_irq_seen);
        g_last_irq_seen = cur_irq;
        atomic_store_explicit(&g_i2s_locked, locked, memory_order_release);
    }
}

void migry_audio_set_mute(bool mute) {
    atomic_store_explicit(&g_soft_mute, mute, memory_order_release);
}

bool migry_audio_is_i2s_locked(void) {
    return atomic_load_explicit(&g_i2s_locked, memory_order_acquire);
}

bool migry_audio_is_usb_streaming(void) {
    return atomic_load_explicit(&g_usb_in_active, memory_order_acquire) ||
           atomic_load_explicit(&g_usb_out_active, memory_order_acquire);
}

void migry_audio_get_meters(migry_audio_meters_t *out, bool reset_peaks) {
    if (out == NULL) {
        return;
    }
    migry_meter_snapshot(&g_meters, out, reset_peaks);
    out->fb_10_14          = atomic_load_explicit(&g_last_fb_10_14, memory_order_relaxed);
    out->i2s_locked        = migry_audio_is_i2s_locked();
    out->usb_streaming_in  = atomic_load_explicit(&g_usb_in_active, memory_order_acquire);
    out->usb_streaming_out = atomic_load_explicit(&g_usb_out_active, memory_order_acquire);
    out->rx_overruns       = atomic_load_explicit(&g_rx_overruns, memory_order_relaxed);
    out->rx_underruns      = atomic_load_explicit(&g_rx_underruns, memory_order_relaxed);
    out->tx_overruns       = atomic_load_explicit(&g_tx_overruns, memory_order_relaxed);
    out->tx_underruns      = atomic_load_explicit(&g_tx_underruns, memory_order_relaxed);
}

#else /* MIGRY_HOST_TEST */

// Host-test stubs for runtime wrappers (unit tests exercise pure-C functions directly)
static migry_meter_state_t g_host_meters;
static _Atomic bool        g_host_muted = false;

void migry_audio_init(void) {
    migry_meter_reset(&g_host_meters);
    atomic_store_explicit(&g_host_muted, false, memory_order_relaxed);
}

void migry_audio_task(void) {
}

void migry_audio_set_mute(bool mute) {
    atomic_store_explicit(&g_host_muted, mute, memory_order_release);
}

bool migry_audio_is_i2s_locked(void) {
    return false;
}

bool migry_audio_is_usb_streaming(void) {
    return false;
}

void migry_audio_get_meters(migry_audio_meters_t *out, bool reset_peaks) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    migry_meter_snapshot(&g_host_meters, out, reset_peaks);
    out->fb_10_14 = MIGRY_FB_NOMINAL_10_14;
}

#endif /* MIGRY_HOST_TEST */
