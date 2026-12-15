/*
 * migry v6.0 - RP2040-Zero Main Firmware
 * TinyUSB Configuration (tusb_config.h)
 *
 * Audio Format:
 *   USB Audio Class 1.0 (UAC1), Full-Speed (12 Mbps)
 *   48,000 Hz, 24-bit packed (S24_3LE, 3 bytes/sample)
 *   IN  (Device -> Host): 3ch -> 432 B/ms nominal, 441 B/ms max (+1 frame async margin)
 *   OUT (Host -> Device): 2ch -> 288 B/ms nominal, 294 B/ms max (+1 frame async margin)
 *   FB  (Device -> Host): 3 B/packet (10.14 fixed-point explicit feedback)
 *   Total payload: 720 B/ms nominal (738 B/ms max), safely within 1023 B/ms FS ISO budget.
 *
 * Note: Requires TinyUSB with UAC1 device support (TinyUSB >= 0.20 / PR #3270).
 */

#ifndef TUSB_CONFIG_H_
#define TUSB_CONFIG_H_

#include "migry_config.h"

#ifdef __cplusplus
extern "C" {
#endif

//--------------------------------------------------------------------+
// Board / MCU Specific Configuration
//--------------------------------------------------------------------+
#ifndef CFG_TUSB_MCU
#define CFG_TUSB_MCU                 OPT_MCU_RP2040
#endif

#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS                  OPT_OS_NONE
#endif

#ifndef CFG_TUSB_DEBUG
#define CFG_TUSB_DEBUG               0
#endif

// Root hub port 0: Full-Speed Device mode
#define CFG_TUSB_RHPORT0_MODE        (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_ENABLED              1
#define CFG_TUD_MAX_SPEED            OPT_MODE_FULL_SPEED

// DMA / memory alignment
#ifndef CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_SECTION
#endif

#ifndef CFG_TUSB_MEM_ALIGN
#define CFG_TUSB_MEM_ALIGN           __attribute__ ((aligned(4)))
#endif

//--------------------------------------------------------------------+
// Device Configuration
//--------------------------------------------------------------------+
#ifndef CFG_TUD_ENDPOINT0_SIZE
#define CFG_TUD_ENDPOINT0_SIZE       64
#endif

// Enabled device classes: Audio only (no CDC/HID/MSC to keep FS bandwidth clean)
#define CFG_TUD_CDC                  0
#define CFG_TUD_MSC                  0
#define CFG_TUD_HID                  0
#define CFG_TUD_MIDI                 0
#define CFG_TUD_VENDOR               0
#define CFG_TUD_AUDIO                1

//--------------------------------------------------------------------+
// UAC1 Audio Class Driver Configuration (3ch IN / 2ch OUT, 48kHz S24_3LE)
//--------------------------------------------------------------------+
#define MIGRY_AUDIO_SAMPLE_RATE      MIGRY_SAMPLE_RATE
#define MIGRY_AUDIO_BYTES_PER_SAMPLE MIGRY_BYTES_PER_SAMPLE
#define MIGRY_AUDIO_BITS_PER_SAMPLE  MIGRY_BITS_PER_SAMPLE
#define MIGRY_AUDIO_CHANNELS_IN      MIGRY_IN_CHANNELS
#define MIGRY_AUDIO_CHANNELS_OUT     MIGRY_OUT_CHANNELS

// Nominal bytes per 1 ms Full-Speed frame
#define MIGRY_AUDIO_FRAME_BYTES_IN   ((MIGRY_AUDIO_SAMPLE_RATE / 1000U) * MIGRY_AUDIO_CHANNELS_IN * MIGRY_AUDIO_BYTES_PER_SAMPLE)   // 432 B/ms
#define MIGRY_AUDIO_FRAME_BYTES_OUT  ((MIGRY_AUDIO_SAMPLE_RATE / 1000U) * MIGRY_AUDIO_CHANNELS_OUT * MIGRY_AUDIO_BYTES_PER_SAMPLE)  // 288 B/ms

// Max packet sizes (+1 sample/frame for Asynchronous clock drift tolerance)
#define MIGRY_AUDIO_EP_SZ_IN         (((MIGRY_AUDIO_SAMPLE_RATE / 1000U) + 1U) * MIGRY_AUDIO_CHANNELS_IN * MIGRY_AUDIO_BYTES_PER_SAMPLE)   // 441 B
#define MIGRY_AUDIO_EP_SZ_OUT        (((MIGRY_AUDIO_SAMPLE_RATE / 1000U) + 1U) * MIGRY_AUDIO_CHANNELS_OUT * MIGRY_AUDIO_BYTES_PER_SAMPLE)  // 294 B
#define MIGRY_AUDIO_EP_SZ_FB         3U  // 10.14 fixed-point (3 bytes on Full-Speed)

// Audio function 1 descriptor length (must match UAC1_AUDIO_FUNC_DESC_LEN in usb_descriptors.h)
// AC (9 + 73 = 82) + AS OUT (61) + AS IN (52) = 195 bytes
#define CFG_TUD_AUDIO_FUNC_1_DESC_LEN                    195
#define CFG_TUD_AUDIO_FUNC_1_N_AS_INT                    2
#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ                 64

// Enable IN (3ch Mic/Line), OUT (2ch Speaker/Line), and Explicit Feedback EP
#define CFG_TUD_AUDIO_ENABLE_EP_IN                       1
#define CFG_TUD_AUDIO_EP_IN_FLOW_CONTROL                 1
#define CFG_TUD_AUDIO_ENABLE_EP_OUT                      1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP                 1
#define CFG_TUD_AUDIO_ENABLE_INTERRUPT_EP                0

// Keep automatic 16.16 -> 10.14 format conversion enabled for Full-Speed UAC1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_FORMAT_CORRECTION  1

// Format & channel counts
#define CFG_TUD_AUDIO_FUNC_1_N_FORMATS                   1
#define CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE             MIGRY_AUDIO_SAMPLE_RATE

#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX               MIGRY_AUDIO_CHANNELS_IN
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX               MIGRY_AUDIO_CHANNELS_OUT

#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_TX  MIGRY_AUDIO_BYTES_PER_SAMPLE
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_TX          MIGRY_AUDIO_BITS_PER_SAMPLE
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_RX  MIGRY_AUDIO_BYTES_PER_SAMPLE
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX          MIGRY_AUDIO_BITS_PER_SAMPLE

// Endpoint hardware packet buffer sizes
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SZ_MAX                MIGRY_AUDIO_EP_SZ_IN
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX               MIGRY_AUDIO_EP_SZ_OUT

// Software ring buffer (FIFO) sizes: 4 ms depth for jitter absorption without XRUN
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ             (4U * MIGRY_AUDIO_EP_SZ_IN)   // 1764 bytes
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ            (4U * MIGRY_AUDIO_EP_SZ_OUT)  // 1176 bytes

// Audio FIFO size aliases (used by newer TinyUSB audio driver versions)
#define CFG_TUD_AUDIO_EP_SZ_IN                           MIGRY_AUDIO_EP_SZ_IN
#define CFG_TUD_AUDIO_EP_SZ_OUT                          MIGRY_AUDIO_EP_SZ_OUT

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H_ */
