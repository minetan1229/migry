/*
 * migry v6.0 - RP2040-Zero Main Firmware
 * I2S Slave + UAC1 3in/2out Audio Engine Interface (i2s_audio.h)
 *
 * Architecture:
 *   - PIO0 SM0/SM1 (DIN1/DIN2) + DMA ping-pong -> 3ch IN SPSC ring -> USB IN (432 B/ms)
 *   - USB OUT (288 B/ms) -> 2ch OUT SPSC ring -> DMA ping-pong -> PIO0 SM2 (DOUT)
 *   - 10.14 Explicit Async Feedback EP driven by OUT ring fill level
 *   - Lock-free atomic peak/clip meter snapshot for Core 1 telemetry
 *
 * Build modes:
 *   - Default (RP2040 Pico SDK): full PIO0 + DMA + TinyUSB UAC1 callbacks
 *   - -DMIGRY_HOST_TEST        : pure C11 core (ring buffers, S24_3LE pack/unpack,
 *                                10.14 feedback PI controller, peak/clip meters)
 *                                testable on host Linux with gcc -std=c11.
 */

#ifndef MIGRY_I2S_AUDIO_H_
#define MIGRY_I2S_AUDIO_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "migry_config.h"

#ifdef __cplusplus
extern "C" {
#endif

//--------------------------------------------------------------------+
// Audio Buffer & Feedback Constants
//--------------------------------------------------------------------+
// Power-of-two ring capacity in frames (512 frames = 10.67 ms @ 48 kHz)
#define MIGRY_AUDIO_RING_FRAMES         512U
#define MIGRY_AUDIO_RING_MASK           (MIGRY_AUDIO_RING_FRAMES - 1U)

// DMA ping-pong half-buffer length (48 frames = 1.0 ms @ 48 kHz)
#define MIGRY_AUDIO_DMA_FRAMES          MIGRY_FRAMES_PER_MS
#define MIGRY_AUDIO_DMA_WORDS           (MIGRY_AUDIO_DMA_FRAMES * 2U)  // 96 stereo words

// Target OUT ring fill level for Async Feedback controller (3.0 ms = 144 frames)
#define MIGRY_AUDIO_OUT_TARGET_FRAMES   (3U * MIGRY_FRAMES_PER_MS)

// 10.14 fixed-point feedback constants (samples per 1 ms Full-Speed frame)
#define MIGRY_FB_NOMINAL_10_14          (48U << 14)                 // 0x0C0000 = 48.000
#define MIGRY_FB_MIN_10_14              ((47U << 14) + 12288U)      // 0x0BF000 = 47.750 (-5208 ppm)
#define MIGRY_FB_MAX_10_14              ((48U << 14) + 4096U)       // 0x0C1000 = 48.250 (+5208 ppm)

// 24-bit full-scale & clip threshold (matches PROTOCOL.md clip_mask bits)
#define MIGRY_S24_MAX                   8388607
#define MIGRY_S24_MIN                   (-8388608)
#define MIGRY_CLIP_THRESHOLD_24BIT      0x7F0000U  // ~ -0.07 dBFS (8,323,072)

#define MIGRY_CLIP_BIT_IN1              (1U << 0)
#define MIGRY_CLIP_BIT_IN2              (1U << 1)
#define MIGRY_CLIP_BIT_IN3              (1U << 2)
#define MIGRY_CLIP_BIT_OUT_L            (1U << 3)
#define MIGRY_CLIP_BIT_OUT_R            (1U << 4)

//--------------------------------------------------------------------+
// Pure-C Audio Data Structures (Host-Testable & RP2040 Shared)
//--------------------------------------------------------------------+

typedef struct {
    int32_t ch[MIGRY_IN_CHANNELS];      // Signed 24-bit (sign-extended in int32_t)
} migry_frame_3in_t;

typedef struct {
    int32_t ch[MIGRY_OUT_CHANNELS];     // Signed 24-bit (sign-extended in int32_t)
} migry_frame_2out_t;

// Lock-free Single-Producer Single-Consumer (SPSC) 3ch IN ring buffer
typedef struct {
    migry_frame_3in_t buf[MIGRY_AUDIO_RING_FRAMES];
    _Atomic uint32_t  head;             // Written by producer (I2S RX DMA ISR)
    _Atomic uint32_t  tail;             // Written by consumer (USB IN task/CB)
} migry_ring_3in_t;

// Lock-free Single-Producer Single-Consumer (SPSC) 2ch OUT ring buffer
typedef struct {
    migry_frame_2out_t buf[MIGRY_AUDIO_RING_FRAMES];
    _Atomic uint32_t   head;            // Written by producer (USB OUT CB)
    _Atomic uint32_t   tail;            // Written by consumer (I2S TX DMA ISR)
} migry_ring_2out_t;

// 10.14 Asynchronous Feedback PI Controller
typedef struct {
    uint32_t target_frames;
    int32_t  integrator;
    uint32_t last_fb_10_14;
} migry_fb_ctrl_t;

// Lock-free atomic meter accumulator (written by Core 0 / DMA, read by Core 1)
typedef struct {
    _Atomic uint32_t in_peak_abs[MIGRY_IN_CHANNELS];
    _Atomic uint32_t out_peak_abs[MIGRY_OUT_CHANNELS];
    _Atomic uint32_t clip_mask;
} migry_meter_state_t;

// Snapshot returned to Core 1 telemetry / IPS / LED engine
typedef struct {
    uint32_t in_peak_abs[MIGRY_IN_CHANNELS];
    uint32_t out_peak_abs[MIGRY_OUT_CHANNELS];
    uint8_t  in_lvl[MIGRY_IN_CHANNELS];     // 0..255 (-96 dBFS -> 0, 0 dBFS -> 255)
    uint8_t  out_lvl[MIGRY_OUT_CHANNELS];   // 0..255 (-96 dBFS -> 0, 0 dBFS -> 255)
    uint8_t  clip_mask;                     // bit0..2=IN1..3, bit3..4=OUT_L/R
    uint32_t fb_10_14;                      // Current 10.14 feedback value
    bool     i2s_locked;                    // True when external BCK/LRCK DMA is active
    bool     usb_streaming_in;              // True when UAC1 AS IN Alt 1 is active
    bool     usb_streaming_out;             // True when UAC1 AS OUT Alt 1 is active
    uint32_t rx_overruns;                   // I2S RX -> USB IN ring overruns
    uint32_t rx_underruns;                  // USB IN read underruns
    uint32_t tx_overruns;                   // USB OUT -> I2S TX ring overruns
    uint32_t tx_underruns;                  // I2S TX DMA underruns
} migry_audio_meters_t;

//--------------------------------------------------------------------+
// Pure-C Core API (Always Available, Including MIGRY_HOST_TEST)
//--------------------------------------------------------------------+

// 24-bit PIO word & S24_3LE conversion helpers
int32_t  migry_s24_from_pio_rx(uint32_t raw24);
uint32_t migry_s24_to_pio_tx(int32_t sample);
void     migry_pack_s24_3le(uint8_t *dst, int32_t sample);
int32_t  migry_unpack_s24_3le(const uint8_t *src);

// Bulk frame packing/unpacking:
//   3in: DIN1(L=CH1, R=CH2) + DIN2(L=CH3, R=VREF_2V5 discarded) -> S24_3LE (9 B/frame)
//   2out: S24_3LE (6 B/frame) -> PIO0 TX left-justified 32-bit stereo words (2 words/frame)
void migry_audio_pack_3in_frames(uint8_t *dst_s24_3le,
                                 const uint32_t *din1_lr,
                                 const uint32_t *din2_lr,
                                 uint32_t num_frames,
                                 bool mute);

void migry_audio_unpack_2out_frames(uint32_t *dst_pio_lr,
                                    const uint8_t *src_s24_3le,
                                    uint32_t num_frames,
                                    bool mute);

// SPSC ring buffer operations
void     migry_ring_3in_init(migry_ring_3in_t *r);
uint32_t migry_ring_3in_level(const migry_ring_3in_t *r);
uint32_t migry_ring_3in_space(const migry_ring_3in_t *r);
uint32_t migry_ring_3in_push(migry_ring_3in_t *r, const migry_frame_3in_t *frames, uint32_t count);
uint32_t migry_ring_3in_pop(migry_ring_3in_t *r, migry_frame_3in_t *frames, uint32_t count);

void     migry_ring_2out_init(migry_ring_2out_t *r);
uint32_t migry_ring_2out_level(const migry_ring_2out_t *r);
uint32_t migry_ring_2out_space(const migry_ring_2out_t *r);
uint32_t migry_ring_2out_push(migry_ring_2out_t *r, const migry_frame_2out_t *frames, uint32_t count);
uint32_t migry_ring_2out_pop(migry_ring_2out_t *r, migry_frame_2out_t *frames, uint32_t count);

// 10.14 async feedback PI controller
void     migry_fb_init(migry_fb_ctrl_t *fb, uint32_t target_frames);
uint32_t migry_fb_update(migry_fb_ctrl_t *fb, uint32_t current_fill_frames);
uint32_t migry_fb_10_14_to_16_16(uint32_t fb_10_14);

// Peak / clip meter engine
uint8_t  migry_peak_to_u8_lvl(uint32_t peak_abs);
void     migry_meter_reset(migry_meter_state_t *m);
void     migry_meter_update_in(migry_meter_state_t *m, int32_t ch1, int32_t ch2, int32_t ch3);
void     migry_meter_update_out(migry_meter_state_t *m, int32_t out_l, int32_t out_r);
void     migry_meter_snapshot(migry_meter_state_t *m, migry_audio_meters_t *out, bool reset_peaks);

//--------------------------------------------------------------------+
// RP2040 Runtime Audio Engine API (Core 0 init/task, Core 1 telemetry)
//--------------------------------------------------------------------+
void migry_audio_init(void);
void migry_audio_task(void);
void migry_audio_set_mute(bool mute);
bool migry_audio_is_i2s_locked(void);
bool migry_audio_is_usb_streaming(void);
void migry_audio_get_meters(migry_audio_meters_t *out, bool reset_peaks);

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_I2S_AUDIO_H_ */
