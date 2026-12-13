/*
 * migry v6.0 - Step 1 RP2040-Zero UAC1 3in/2out Verification Firmware
 * USB Descriptor Definitions (usb_descriptors.h)
 *
 * Strict USB Audio Class 1.0 (UAC1) Full-Speed Descriptor Layout:
 *   Interface 0: Audio Control (AC)
 *   Interface 1: Audio Streaming OUT (2ch, 48kHz, S24_3LE) + Explicit Feedback EP
 *   Interface 2: Audio Streaming IN  (3ch, 48kHz, S24_3LE)
 */

#ifndef USB_DESCRIPTORS_H_
#define USB_DESCRIPTORS_H_

#include <stdint.h>
#include "tusb.h"

//--------------------------------------------------------------------+
// Interface Numbers
//--------------------------------------------------------------------+
enum {
    ITF_NUM_AUDIO_CONTROL       = 0,
    ITF_NUM_AUDIO_STREAMING_OUT = 1,
    ITF_NUM_AUDIO_STREAMING_IN  = 2,
    ITF_NUM_TOTAL               = 3
};

//--------------------------------------------------------------------+
// Endpoint Addresses (RP2040 USB Full-Speed)
//--------------------------------------------------------------------+
#define EPNUM_AUDIO_OUT     0x01U   // EP1 OUT: 2ch 48kHz S24_3LE Async Data OUT (294 B max)
#define EPNUM_AUDIO_IN      0x81U   // EP1 IN : 3ch 48kHz S24_3LE Async Data IN  (441 B max)
#define EPNUM_AUDIO_FB      0x82U   // EP2 IN : Explicit Feedback 10.14 (3 B, bRefresh=3 -> 8ms)

//--------------------------------------------------------------------+
// UAC1 Entity IDs
//--------------------------------------------------------------------+
#define UAC1_ENTITY_SPK_INPUT_TERMINAL   0x01U  // USB Streaming (2ch)
#define UAC1_ENTITY_SPK_FEATURE_UNIT     0x02U  // 2ch Feature Unit (Master + Ch1 + Ch2)
#define UAC1_ENTITY_SPK_OUTPUT_TERMINAL  0x03U  // Speaker / Line OUT
#define UAC1_ENTITY_MIC_INPUT_TERMINAL   0x04U  // Mic / Line IN (3ch)
#define UAC1_ENTITY_MIC_FEATURE_UNIT     0x05U  // 3ch Feature Unit (Master + Ch1 + Ch2 + Ch3)
#define UAC1_ENTITY_MIC_OUTPUT_TERMINAL  0x06U  // USB Streaming (3ch)

//--------------------------------------------------------------------+
// UAC1 Spec Constants (USB Audio Device Class Spec Release 1.0)
//--------------------------------------------------------------------+
#define UAC1_BCD_ADC                     0x0100U
#define UAC1_INTF_PROTOCOL_NONE          0x00U  // UAC 1.0

// Class-specific descriptor types
#define UAC1_DESC_CS_INTERFACE           0x24U
#define UAC1_DESC_CS_ENDPOINT            0x25U

// AC Interface Descriptor Subtypes (Table A-5)
#define UAC1_AC_SUBTYPE_HEADER           0x01U
#define UAC1_AC_SUBTYPE_INPUT_TERMINAL   0x02U
#define UAC1_AC_SUBTYPE_OUTPUT_TERMINAL  0x03U
#define UAC1_AC_SUBTYPE_FEATURE_UNIT     0x06U

// AS Interface Descriptor Subtypes (Table A-6)
#define UAC1_AS_SUBTYPE_GENERAL          0x01U
#define UAC1_AS_SUBTYPE_FORMAT_TYPE      0x02U

// AS Endpoint Descriptor Subtypes (Table A-8)
#define UAC1_EP_SUBTYPE_GENERAL          0x01U

// Format Type Codes & Audio Data Format Type I Codes
#define UAC1_FORMAT_TYPE_I               0x01U
#define UAC1_FORMAT_PCM                  0x0001U

// Terminal Types (USB Audio Terminal Types 1.0)
#define UAC1_TERM_USB_STREAMING          0x0101U
#define UAC1_TERM_IN_MICROPHONE          0x0201U
#define UAC1_TERM_OUT_SPEAKER            0x0301U

// Feature Unit Control Bitmasks (bControlSize = 1)
#define UAC1_FU_CTRL_NONE                0x00U
#define UAC1_FU_CTRL_MUTE                0x01U
#define UAC1_FU_CTRL_VOLUME              0x02U

// Feature Unit Control Selectors (Table A-11)
#define UAC1_FU_CS_MUTE                  0x01U
#define UAC1_FU_CS_VOLUME                0x02U

// Endpoint Control Selectors (Table A-13)
#define UAC1_EP_CS_SAMPLING_FREQ         0x01U

// UAC1 Request Codes (Table A-9)
#define UAC1_REQ_SET_CUR                 0x01U
#define UAC1_REQ_GET_CUR                 0x81U
#define UAC1_REQ_SET_MIN                 0x02U
#define UAC1_REQ_GET_MIN                 0x82U
#define UAC1_REQ_SET_MAX                 0x03U
#define UAC1_REQ_GET_MAX                 0x83U
#define UAC1_REQ_SET_RES                 0x04U
#define UAC1_REQ_GET_RES                 0x84U

// Isochronous Endpoint bmAttributes
// Bits 1..0: 01 = Isochronous
// Bits 3..2: 01 = Asynchronous (0x04), 10 = Adaptive (0x08), 00 = No Sync (0x00)
#define UAC1_EP_ATTR_ISO_ASYNC           0x05U
#define UAC1_EP_ATTR_ISO_FEEDBACK        0x01U  // UAC1 Table 4-22 (Synch EP)

// Feedback refresh interval: 2^3 = 8 ms (valid range 1..9 in UAC1)
#define UAC1_FB_REFRESH_POW2             0x03U

//--------------------------------------------------------------------+
// Exact Descriptor Length Definitions (Compile-time Verified)
//--------------------------------------------------------------------+
#define UAC1_LEN_STD_CONFIG              9U
#define UAC1_LEN_STD_IF                  9U
#define UAC1_LEN_CS_AC_HEADER(n_as_itf)  (8U + (n_as_itf))          // 10 for 2 AS itfs
#define UAC1_LEN_INPUT_TERMINAL          12U
#define UAC1_LEN_OUTPUT_TERMINAL         9U
#define UAC1_LEN_FEATURE_UNIT(n_ch)      (7U + ((n_ch) + 1U) * 1U)  // 10 (2ch), 11 (3ch)
#define UAC1_LEN_CS_AS_GENERAL           7U
#define UAC1_LEN_CS_AS_FORMAT_I(n_freq)  (8U + 3U * (n_freq))       // 11 for 1 freq
#define UAC1_LEN_STD_AS_ISO_EP           9U
#define UAC1_LEN_CS_AS_ISO_EP            7U
#define UAC1_LEN_STD_AS_SYNC_EP          9U

// Class-Specific Audio Control wTotalLength:
//   Header(10) + SPK_IT(12) + SPK_FU(10) + SPK_OT(9)
//              + MIC_IT(12) + MIC_FU(11) + MIC_OT(9) = 73 bytes
#define UAC1_CS_AC_TOTAL_LEN ( \
    UAC1_LEN_CS_AC_HEADER(2) + \
    UAC1_LEN_INPUT_TERMINAL  + \
    UAC1_LEN_FEATURE_UNIT(2) + \
    UAC1_LEN_OUTPUT_TERMINAL + \
    UAC1_LEN_INPUT_TERMINAL  + \
    UAC1_LEN_FEATURE_UNIT(3) + \
    UAC1_LEN_OUTPUT_TERMINAL )

// Audio Control Interface total = Std AC(9) + CS AC(73) = 82 bytes
#define UAC1_AC_TOTAL_LEN (UAC1_LEN_STD_IF + UAC1_CS_AC_TOTAL_LEN)

// Audio Streaming OUT Interface (2ch + Explicit Feedback):
//   Alt0(9) + Alt1(9) + CS_AS_Gen(7) + FormatI(11) + Std_EP_OUT(9) + CS_EP_OUT(7) + Std_EP_FB(9) = 61 bytes
#define UAC1_AS_OUT_TOTAL_LEN ( \
    UAC1_LEN_STD_IF          + \
    UAC1_LEN_STD_IF          + \
    UAC1_LEN_CS_AS_GENERAL   + \
    UAC1_LEN_CS_AS_FORMAT_I(1) + \
    UAC1_LEN_STD_AS_ISO_EP   + \
    UAC1_LEN_CS_AS_ISO_EP    + \
    UAC1_LEN_STD_AS_SYNC_EP )

// Audio Streaming IN Interface (3ch):
//   Alt0(9) + Alt1(9) + CS_AS_Gen(7) + FormatI(11) + Std_EP_IN(9) + CS_EP_IN(7) = 52 bytes
#define UAC1_AS_IN_TOTAL_LEN ( \
    UAC1_LEN_STD_IF          + \
    UAC1_LEN_STD_IF          + \
    UAC1_LEN_CS_AS_GENERAL   + \
    UAC1_LEN_CS_AS_FORMAT_I(1) + \
    UAC1_LEN_STD_AS_ISO_EP   + \
    UAC1_LEN_CS_AS_ISO_EP )

// Total Audio Function length = 82 + 61 + 52 = 195 bytes
#define UAC1_AUDIO_FUNC_DESC_LEN ( \
    UAC1_AC_TOTAL_LEN     + \
    UAC1_AS_OUT_TOTAL_LEN + \
    UAC1_AS_IN_TOTAL_LEN )

// Total Configuration Descriptor length = 9 + 195 = 204 bytes
#define CONFIG_TOTAL_LEN (UAC1_LEN_STD_CONFIG + UAC1_AUDIO_FUNC_DESC_LEN)

// Compile-time sanity checks against tusb_config.h
_Static_assert(UAC1_CS_AC_TOTAL_LEN     == 73U,  "UAC1_CS_AC_TOTAL_LEN mismatch");
_Static_assert(UAC1_AC_TOTAL_LEN        == 82U,  "UAC1_AC_TOTAL_LEN mismatch");
_Static_assert(UAC1_AS_OUT_TOTAL_LEN    == 61U,  "UAC1_AS_OUT_TOTAL_LEN mismatch");
_Static_assert(UAC1_AS_IN_TOTAL_LEN     == 52U,  "UAC1_AS_IN_TOTAL_LEN mismatch");
_Static_assert(UAC1_AUDIO_FUNC_DESC_LEN == 195U, "UAC1_AUDIO_FUNC_DESC_LEN mismatch");
_Static_assert(CONFIG_TOTAL_LEN         == 204U, "CONFIG_TOTAL_LEN mismatch");
_Static_assert(CFG_TUD_AUDIO_FUNC_1_DESC_LEN == UAC1_AUDIO_FUNC_DESC_LEN,
               "CFG_TUD_AUDIO_FUNC_1_DESC_LEN must match UAC1_AUDIO_FUNC_DESC_LEN");

// Little-endian helpers (independent of TinyUSB macro variations)
#define MIGRY_U16_LE(v)  (uint8_t)((v) & 0xFFU), (uint8_t)(((v) >> 8) & 0xFFU)
#define MIGRY_U24_LE(v)  (uint8_t)((v) & 0xFFU), (uint8_t)(((v) >> 8) & 0xFFU), (uint8_t)(((v) >> 16) & 0xFFU)

#endif /* USB_DESCRIPTORS_H_ */
