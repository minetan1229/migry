/*
 * migry v6.0 - Step 1 RP2040-Zero UAC1 3in/2out Verification Firmware
 * Main Application (main.c)
 *
 * Features:
 *   - USB Audio Class 1.0 Full-Speed: 48 kHz / 24-bit packed (S24_3LE)
 *   - 3ch IN  (432 B/ms nominal): Default 3ch independent sine wave generator
 *       CH1 = 440 Hz, CH2 = 660 Hz, CH3 = 880 Hz (-6 dBFS)
 *     Clean hook: audio_fill_tx_3ch() for later PIO0 I2S DMA (PCM1808) drop-in.
 *   - 2ch OUT (288 B/ms nominal): Asynchronous OUT with Explicit Feedback EP
 *     reporting 48.000 samples/ms in 10.14 fixed-point (0x0C0000 on wire).
 *     Clean hook: audio_consume_rx_2ch() for later DAC/I2S TX DMA drop-in.
 *   - UART0 (GP0/GP1, 460800 bps): 1-second telemetry reporting RX packets,
 *     RX frames, drops, underruns, TX packets/underruns, and feedback value.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "bsp/board_api.h"
#include "tusb.h"
#include "usb_descriptors.h"

#if !defined(TUSB_VERSION_NUMBER) || (TUSB_VERSION_NUMBER < 2000)
#error "migry Step 1 UAC1 firmware requires TinyUSB >= 0.20.0 (pass -DPICO_TINYUSB_PATH=<path> to cmake)"
#endif

//--------------------------------------------------------------------+
// Configuration & Constants
//--------------------------------------------------------------------+
#define UART_TELEMETRY_ID       uart0
#define UART_TELEMETRY_BAUD     460800U
#define UART_TELEMETRY_TX_PIN   0U
#define UART_TELEMETRY_RX_PIN   1U

#define AUDIO_FRAMES_PER_MS     (MIGRY_AUDIO_SAMPLE_RATE / 1000U)  // 48 frames/ms
#define AUDIO_IN_FRAME_BYTES    (MIGRY_AUDIO_CHANNELS_IN  * MIGRY_AUDIO_BYTES_PER_SAMPLE)  // 9 B/frame
#define AUDIO_OUT_FRAME_BYTES   (MIGRY_AUDIO_CHANNELS_OUT * MIGRY_AUDIO_BYTES_PER_SAMPLE)  // 6 B/frame

// 48.000 samples/ms in TinyUSB 16.16 format (converted to 10.14 = 0x0C0000 on Full-Speed)
#define FEEDBACK_48KHZ_16_16    (48U << 16)
#define FEEDBACK_48KHZ_10_14    (48U << 14)

// Sine wave generator parameters (Q23 signed: max = +/- 8,388,607; -6 dBFS ~= 4,194,304)
#define SINE_LUT_BITS           10U
#define SINE_LUT_SIZE           (1U << SINE_LUT_BITS)  // 1024 entries
#define SINE_LUT_MASK           (SINE_LUT_SIZE - 1U)
#define SINE_AMPLITUDE_24BIT    4194304.0f             // -6.02 dBFS

#define CH1_FREQ_HZ             440U
#define CH2_FREQ_HZ             660U
#define CH3_FREQ_HZ             880U

#define PHASE_INC_FROM_HZ(hz)   ((uint32_t)(((uint64_t)(hz) << 32) / (uint64_t)MIGRY_AUDIO_SAMPLE_RATE))

//--------------------------------------------------------------------+
// Global State & Telemetry Counters
//--------------------------------------------------------------------+
typedef struct {
    volatile uint32_t rx_packets;
    volatile uint32_t rx_frames;
    volatile uint32_t rx_drops;
    volatile uint32_t rx_underruns;
    volatile uint32_t tx_packets;
    volatile uint32_t tx_frames;
    volatile uint32_t tx_underruns;
    volatile int32_t  rx_peak_abs;
} audio_stats_t;

static audio_stats_t g_stats = {0};

static volatile bool     g_out_streaming   = false;
static volatile bool     g_in_streaming    = false;
static volatile uint32_t g_current_rate    = MIGRY_AUDIO_SAMPLE_RATE;
static volatile uint32_t g_feedback_16_16  = FEEDBACK_48KHZ_16_16;
static volatile uint32_t g_tx_pending_pkts = 0;
static volatile uint64_t g_last_rx_us      = 0;

// UAC1 Feature Unit control states
static uint8_t g_spk_mute = 0;
static int16_t g_spk_vol  = 0;       // 0 dB (1/256 dB units)
static uint8_t g_mic_mute = 0;

// Audio working buffers (1 ms nominal + 1 sample margin)
static uint8_t g_tx_buf[MIGRY_AUDIO_EP_SZ_IN];
static uint8_t g_rx_buf[MIGRY_AUDIO_EP_SZ_OUT];

// Sine LUT & 32-bit phase accumulators for CH1/CH2/CH3
static int32_t  g_sine_lut[SINE_LUT_SIZE];
static uint32_t g_phase[MIGRY_AUDIO_CHANNELS_IN] = {0, 0, 0};
static const uint32_t g_phase_inc[MIGRY_AUDIO_CHANNELS_IN] = {
    PHASE_INC_FROM_HZ(CH1_FREQ_HZ),
    PHASE_INC_FROM_HZ(CH2_FREQ_HZ),
    PHASE_INC_FROM_HZ(CH3_FREQ_HZ),
};

//--------------------------------------------------------------------+
// 24-bit Packed (S24_3LE) Helpers & Sine LUT
//--------------------------------------------------------------------+
static void synth_init_lut(void) {
    const float two_pi = 6.28318530717958647692f;
    for (uint32_t i = 0; i < SINE_LUT_SIZE; i++) {
        float angle = (two_pi * (float)i) / (float)SINE_LUT_SIZE;
        g_sine_lut[i] = (int32_t)(sinf(angle) * SINE_AMPLITUDE_24BIT);
    }
}

static inline void pack_s24_3le(uint8_t *dst, int32_t sample) {
    dst[0] = (uint8_t)((uint32_t)sample & 0xFFU);
    dst[1] = (uint8_t)(((uint32_t)sample >> 8) & 0xFFU);
    dst[2] = (uint8_t)(((uint32_t)sample >> 16) & 0xFFU);
}

static inline int32_t unpack_s24_3le(const uint8_t *src) {
    uint32_t u = ((uint32_t)src[0]) |
                 ((uint32_t)src[1] << 8) |
                 ((uint32_t)src[2] << 16);
    if (u & 0x00800000U) {
        u |= 0xFF000000U;  // Sign-extend 24-bit -> 32-bit
    }
    return (int32_t)u;
}

static inline int32_t synth_next_sample(uint8_t ch) {
    uint32_t ph   = g_phase[ch];
    uint32_t idx  = ph >> (32U - SINE_LUT_BITS);
    uint32_t frac = (ph >> (32U - SINE_LUT_BITS - 12U)) & 0xFFFU;  // 12-bit frac
    int32_t  s0   = g_sine_lut[idx & SINE_LUT_MASK];
    int32_t  s1   = g_sine_lut[(idx + 1U) & SINE_LUT_MASK];
    g_phase[ch]   = ph + g_phase_inc[ch];
    return s0 + (int32_t)(((int64_t)(s1 - s0) * (int64_t)frac) >> 12);
}

//--------------------------------------------------------------------+
// PIO0 I2S DMA Integration Hooks (Drop-in Replacement Points)
//--------------------------------------------------------------------+

/*
 * Fill `num_frames` of interleaved 3-channel 24-bit packed (S24_3LE) samples
 * into `dst_buf` (size >= num_frames * 9 bytes) for USB IN streaming.
 *
 * Step 1 default: generates independent 440 Hz / 660 Hz / 880 Hz sine waves
 * so USB endurance testing runs without PCM1808 hardware connected.
 * Define MIGRY_USE_PIO_I2S and replace the body with PIO0 I2S RX DMA ring read.
 */
void audio_fill_tx_3ch(uint8_t *dst_buf, uint32_t num_frames) {
#ifdef MIGRY_USE_PIO_I2S
    // TODO(Step 4): Copy `num_frames` interleaved 3ch S24_3LE samples from
    // PIO0 I2S RX DMA ring buffer (PCM1808 x2).
    memset(dst_buf, 0, num_frames * AUDIO_IN_FRAME_BYTES);
#else
    uint8_t *p = dst_buf;
    if (g_mic_mute) {
        memset(dst_buf, 0, num_frames * AUDIO_IN_FRAME_BYTES);
        return;
    }
    for (uint32_t f = 0; f < num_frames; f++) {
        pack_s24_3le(p, synth_next_sample(0)); p += 3;  // CH1: 440 Hz
        pack_s24_3le(p, synth_next_sample(1)); p += 3;  // CH2: 660 Hz
        pack_s24_3le(p, synth_next_sample(2)); p += 3;  // CH3: 880 Hz
    }
#endif
}

/*
 * Consume `num_frames` of interleaved 2-channel 24-bit packed (S24_3LE) samples
 * received from USB OUT streaming (`src_buf`, size = num_frames * 6 bytes).
 *
 * Step 1 default: monitors peak amplitude for telemetry verification.
 * Define MIGRY_USE_PIO_I2S and replace the body with PIO0 I2S TX DMA ring write.
 */
void audio_consume_rx_2ch(const uint8_t *src_buf, uint32_t num_frames) {
#ifdef MIGRY_USE_PIO_I2S
    // TODO(Step 4): Push `num_frames` interleaved 2ch S24_3LE samples to
    // PIO0 I2S TX DMA ring buffer (DAC).
    (void) src_buf;
    (void) num_frames;
#else
    int32_t peak = g_stats.rx_peak_abs;
    const uint8_t *p = src_buf;
    for (uint32_t f = 0; f < num_frames; f++) {
        int32_t l = unpack_s24_3le(p); p += 3;
        int32_t r = unpack_s24_3le(p); p += 3;
        int32_t al = (l < 0) ? -l : l;
        int32_t ar = (r < 0) ? -r : r;
        if (al > peak) peak = al;
        if (ar > peak) peak = ar;
    }
    g_stats.rx_peak_abs = peak;
#endif
}

//--------------------------------------------------------------------+
// TinyUSB Device & Audio Class 1.0 Callbacks
//--------------------------------------------------------------------+

// Initialize explicit feedback value before host selects Alt 1 so the very
// first feedback packet sent by TinyUSB is 48.000 samples/ms (not 0x000000).
void tud_mount_cb(void) {
    g_feedback_16_16 = FEEDBACK_48KHZ_16_16;
    tud_audio_fb_set(g_feedback_16_16);
}

// Called by TinyUSB on each USB IN isochronous transfer completion (SOF-locked).
// Signals audio_task() to push the next 1 ms (48-frame) packet into the TX FIFO.
bool tud_audio_tx_done_isr(uint8_t rhport, uint16_t n_bytes_sent, uint8_t func_id,
                           uint8_t ep_in, uint8_t cur_alt_setting) {
    (void) rhport;
    (void) n_bytes_sent;
    (void) func_id;
    (void) ep_in;
    if (cur_alt_setting != 0 && g_in_streaming) {
        if (g_tx_pending_pkts < 4U) {
            g_tx_pending_pkts++;
        }
    }
    return true;
}

// Explicit Feedback configuration: report 48.000 samples/ms in 10.14 format
void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf,
                                  audio_feedback_params_t *feedback_param) {
    (void) func_id;
    (void) alt_itf;
    // Manual explicit feedback via tud_audio_fb_set() (48.000 samples/ms)
    feedback_param->method      = AUDIO_FEEDBACK_METHOD_DISABLED;
    feedback_param->sample_freq = g_current_rate;
}

// Interface alternate setting opened (Alt 1 = streaming active)
bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    (void) rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex);
    uint8_t const alt = tu_u16_low(p_request->wValue);

    if (itf == ITF_NUM_AUDIO_STREAMING_OUT) {
        g_out_streaming = (alt != 0);
        if (g_out_streaming) {
            g_feedback_16_16 = FEEDBACK_48KHZ_16_16;
            tud_audio_fb_set(g_feedback_16_16);
            g_last_rx_us = time_us_64();
        }
    } else if (itf == ITF_NUM_AUDIO_STREAMING_IN) {
        g_in_streaming = (alt != 0);
        if (g_in_streaming) {
            // Reset phase and prefill 2 ms of audio into TX FIFO to prevent startup ZLP
            g_phase[0] = 0;
            g_phase[1] = 0;
            g_phase[2] = 0;
            g_tx_pending_pkts = 2U;
        } else {
            g_tx_pending_pkts = 0U;
        }
    }
    return true;
}

// Interface alternate setting closed (Alt 0 = zero bandwidth)
bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    (void) rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex);
    uint8_t const alt = tu_u16_low(p_request->wValue);

    if (itf == ITF_NUM_AUDIO_STREAMING_OUT && alt == 0) {
        g_out_streaming = false;
    } else if (itf == ITF_NUM_AUDIO_STREAMING_IN && alt == 0) {
        g_in_streaming = false;
    }
    return true;
}

// UAC1 Endpoint Control Requests (SET_CUR / GET_CUR for Sampling Frequency)
bool tud_audio_set_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff) {
    (void) rhport;
    uint8_t const ctrl_sel = tu_u16_high(p_request->wValue);

    if (ctrl_sel == UAC1_EP_CS_SAMPLING_FREQ && p_request->bRequest == UAC1_REQ_SET_CUR) {
        if (p_request->wLength >= 3) {
            uint32_t req_rate = ((uint32_t)pBuff[0]) |
                                ((uint32_t)pBuff[1] << 8) |
                                ((uint32_t)pBuff[2] << 16);
            if (req_rate == MIGRY_AUDIO_SAMPLE_RATE) {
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

// UAC1 Entity Control Requests (Feature Units: Mute & Volume)
bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff) {
    (void) rhport;
    uint8_t const entity_id = tu_u16_high(p_request->wIndex);
    uint8_t const ctrl_sel  = tu_u16_high(p_request->wValue);

    if (entity_id == UAC1_ENTITY_SPK_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->wLength >= 1) {
            g_spk_mute = pBuff[0];
            return true;
        }
        if (ctrl_sel == UAC1_FU_CS_VOLUME && p_request->wLength >= 2) {
            g_spk_vol = (int16_t)((uint16_t)pBuff[0] | ((uint16_t)pBuff[1] << 8));
            return true;
        }
    } else if (entity_id == UAC1_ENTITY_MIC_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->wLength >= 1) {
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
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &g_spk_mute, sizeof(g_spk_mute));
        }
        if (ctrl_sel == UAC1_FU_CS_VOLUME) {
            int16_t val = 0;
            switch (p_request->bRequest) {
                case UAC1_REQ_GET_CUR: val = g_spk_vol; break;
                case UAC1_REQ_GET_MIN: val = (int16_t)(-64 * 256); break;  // -64 dB
                case UAC1_REQ_GET_MAX: val = (int16_t)(0);         break;  //   0 dB
                case UAC1_REQ_GET_RES: val = (int16_t)(256);       break;  //   1 dB
                default: return false;
            }
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &val, sizeof(val));
        }
    } else if (entity_id == UAC1_ENTITY_MIC_FEATURE_UNIT) {
        if (ctrl_sel == UAC1_FU_CS_MUTE && p_request->bRequest == UAC1_REQ_GET_CUR) {
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &g_mic_mute, sizeof(g_mic_mute));
        }
    }
    return false;
}

//--------------------------------------------------------------------+
// Audio Streaming Task (USB-driven TX 3ch IN + RX 2ch OUT + Explicit Feedback)
//--------------------------------------------------------------------+
static void audio_task(void) {
    // 1) Process 3ch IN (Device -> Host, 432 B/ms nominal), paced by USB TX completions
    if (g_in_streaming) {
        const uint32_t expected_tx_bytes = AUDIO_FRAMES_PER_MS * AUDIO_IN_FRAME_BYTES;  // 432 B
        while (g_tx_pending_pkts > 0U) {
            audio_fill_tx_3ch(g_tx_buf, AUDIO_FRAMES_PER_MS);
            uint16_t written = tud_audio_write(g_tx_buf, (uint16_t)expected_tx_bytes);
            g_tx_pending_pkts--;
            if (written == expected_tx_bytes) {
                g_stats.tx_packets++;
                g_stats.tx_frames += AUDIO_FRAMES_PER_MS;
            } else {
                g_stats.tx_underruns++;
                break;
            }
        }
    }

    // 2) Process 2ch OUT (Host -> Device, 288 B/ms nominal) as packets arrive
    if (g_out_streaming) {
        // Keep Explicit Feedback updated at 48.000 samples/ms (10.14 on wire)
        tud_audio_fb_set(g_feedback_16_16);

        uint16_t avail = tud_audio_available();
        if (avail >= AUDIO_OUT_FRAME_BYTES) {
            g_last_rx_us = time_us_64();
            // Drain up to 1 max-size packet (294 B) aligned to whole 6-byte frames
            uint16_t to_read = (avail > sizeof(g_rx_buf)) ? (uint16_t)sizeof(g_rx_buf) : avail;
            to_read -= (uint16_t)(to_read % AUDIO_OUT_FRAME_BYTES);
            uint16_t n_read = tud_audio_read(g_rx_buf, to_read);
            if (n_read > 0U) {
                if ((n_read % AUDIO_OUT_FRAME_BYTES) != 0U) {
                    g_stats.rx_drops++;
                }
                uint32_t frames = n_read / AUDIO_OUT_FRAME_BYTES;
                if (frames > 0U) {
                    audio_consume_rx_2ch(g_rx_buf, frames);
                    g_stats.rx_packets++;
                    g_stats.rx_frames += frames;
                }
            }
            // If FIFO still has > 2 packets backlog, count as overflow/drop risk and drain
            if (tud_audio_available() > (2U * MIGRY_AUDIO_EP_SZ_OUT)) {
                g_stats.rx_drops++;
                while (tud_audio_available() > MIGRY_AUDIO_EP_SZ_OUT) {
                    uint16_t dump = tud_audio_read(g_rx_buf, sizeof(g_rx_buf));
                    if (dump == 0U) break;
                }
            }
        } else {
            // Only flag an RX underrun if no host packet has arrived for > 5 ms
            uint64_t now_us = time_us_64();
            if (g_last_rx_us != 0ULL && (now_us - g_last_rx_us) > 5000ULL) {
                g_stats.rx_underruns++;
                g_last_rx_us = now_us;
            }
        }
    }
}

//--------------------------------------------------------------------+
// UART0 Telemetry Task (1-second interval, GP0/GP1, 460800 bps)
//--------------------------------------------------------------------+
static void uart_telemetry_init(void) {
    uart_init(UART_TELEMETRY_ID, UART_TELEMETRY_BAUD);
    gpio_set_function(UART_TELEMETRY_TX_PIN, GPIO_FUNC_UART);
    gpio_set_function(UART_TELEMETRY_RX_PIN, GPIO_FUNC_UART);
    uart_set_format(UART_TELEMETRY_ID, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(UART_TELEMETRY_ID, true);
}

static void telemetry_task_1s(void) {
    static uint64_t last_print_us = 0;
    static uint32_t elapsed_sec   = 0;
    static uint32_t prev_rx_pkt   = 0;
    static uint32_t prev_tx_pkt   = 0;

    uint64_t now_us = time_us_64();
    if (now_us - last_print_us < 1000000ULL) {
        return;
    }
    last_print_us = now_us;
    elapsed_sec++;

    uint32_t rx_pkt  = g_stats.rx_packets;
    uint32_t rx_frm  = g_stats.rx_frames;
    uint32_t rx_drop = g_stats.rx_drops;
    uint32_t rx_urun = g_stats.rx_underruns;
    uint32_t tx_pkt  = g_stats.tx_packets;
    uint32_t tx_urun = g_stats.tx_underruns;
    int32_t  peak    = g_stats.rx_peak_abs;
    g_stats.rx_peak_abs = 0;

    uint32_t rx_pps = rx_pkt - prev_rx_pkt;
    uint32_t tx_pps = tx_pkt - prev_tx_pkt;
    prev_rx_pkt = rx_pkt;
    prev_tx_pkt = tx_pkt;

    uint32_t fb_10_14 = g_feedback_16_16 >> 2;  // 0x0C0000 = 48.000 samples/ms

    printf("[t=%04lus] OUT:act=%u pkt=%lu(%lu/s) frm=%lu drop=%lu urun=%lu peak=%ld fb=0x%06lX | "
           "IN:act=%u pkt=%lu(%lu/s) urun=%lu\r\n",
           (unsigned long)elapsed_sec,
           (unsigned)(g_out_streaming ? 1U : 0U),
           (unsigned long)rx_pkt,
           (unsigned long)rx_pps,
           (unsigned long)rx_frm,
           (unsigned long)rx_drop,
           (unsigned long)rx_urun,
           (long)peak,
           (unsigned long)fb_10_14,
           (unsigned)(g_in_streaming ? 1U : 0U),
           (unsigned long)tx_pkt,
           (unsigned long)tx_pps,
           (unsigned long)tx_urun);
}

//--------------------------------------------------------------------+
// Main Entry Point
//--------------------------------------------------------------------+
int main(void) {
    board_init();
    stdio_init_all();
    uart_telemetry_init();
    synth_init_lut();

    printf("\r\n=== migry v6.0 Step 1: RP2040-Zero UAC1 3in/2out Test ===\r\n");
    printf("Format : 48000 Hz, S24_3LE (24-bit packed), 3ch IN (432B/ms) + 2ch OUT (288B/ms)\r\n");
    printf("Sync   : Async OUT + Explicit FB EP 0x%02X (10.14=0x%06lX), Async IN EP 0x%02X\r\n",
           (unsigned)EPNUM_AUDIO_FB,
           (unsigned long)FEEDBACK_48KHZ_10_14,
           (unsigned)EPNUM_AUDIO_IN);
    printf("Synth  : CH1=%uHz, CH2=%uHz, CH3=%uHz (-6dBFS)\r\n",
           (unsigned)CH1_FREQ_HZ, (unsigned)CH2_FREQ_HZ, (unsigned)CH3_FREQ_HZ);

    tusb_init();

    while (true) {
        tud_task();
        audio_task();
        telemetry_task_1s();
    }
    return 0;
}
