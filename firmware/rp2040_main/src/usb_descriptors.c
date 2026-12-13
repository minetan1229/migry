/*
 * migry v6.0 - RP2040-Zero Main Firmware
 * USB Descriptors Implementation (usb_descriptors.c)
 *
 * Carried over from Step 1 verified 204-byte UAC1 3in/2out 48kHz/24-bit
 * (S24_3LE) Asynchronous Feedback descriptor with Product string "migry".
 *
 * Configuration Descriptor Total Length: 204 bytes
 *   [  0..  8] Standard Configuration Descriptor           ( 9 B)
 *   [  9.. 17] Standard AC Interface (IF 0, Alt 0)         ( 9 B)
 *   [ 18.. 27] CS AC Header (wTotalLength = 73, 2 AS itfs) (10 B)
 *   [ 28.. 39] SPK Input Terminal  (ID 1, USB -> 2ch)      (12 B)
 *   [ 40.. 49] SPK Feature Unit    (ID 2, 2ch Mute/Vol)    (10 B)
 *   [ 50.. 58] SPK Output Terminal (ID 3, Speaker)         ( 9 B)
 *   [ 59.. 70] MIC Input Terminal  (ID 4, Mic -> 3ch)      (12 B)
 *   [ 71.. 81] MIC Feature Unit    (ID 5, 3ch Mute)        (11 B)
 *   [ 82.. 90] MIC Output Terminal (ID 6, USB)             ( 9 B)
 *   [ 91.. 99] Standard AS OUT IF  (IF 1, Alt 0, 0 EP)     ( 9 B)
 *   [100..108] Standard AS OUT IF  (IF 1, Alt 1, 2 EP)     ( 9 B)
 *   [109..115] CS AS OUT General   (Link ID 1, PCM)        ( 7 B)
 *   [116..126] CS AS OUT Format I  (2ch, 3B, 24bit, 48kHz) (11 B)
 *   [127..135] Std AS OUT Iso EP   (EP 0x01, 294 B, fb=82) ( 9 B)
 *   [136..142] CS AS OUT Iso EP    (Sampling Freq Ctrl)    ( 7 B)
 *   [143..151] Std AS OUT Sync EP  (EP 0x82, 3 B, 10.14)   ( 9 B)
 *   [152..160] Standard AS IN IF   (IF 2, Alt 0, 0 EP)     ( 9 B)
 *   [161..169] Standard AS IN IF   (IF 2, Alt 1, 1 EP)     ( 9 B)
 *   [170..176] CS AS IN General    (Link ID 6, PCM)        ( 7 B)
 *   [177..187] CS AS IN Format I   (3ch, 3B, 24bit, 48kHz) (11 B)
 *   [188..196] Std AS IN Iso EP    (EP 0x81, 441 B)        ( 9 B)
 *   [197..203] CS AS IN Iso EP     (Sampling Freq Ctrl)    ( 7 B)
 */

#include <stddef.h>
#include <string.h>
#include "usb_descriptors.h"

//--------------------------------------------------------------------+
// Device Descriptor (18 bytes)
//--------------------------------------------------------------------+
#define USB_VID   0xCafe
#define USB_PID   0x6001
#define USB_BCD   0x0200  // USB 2.0 (Full-Speed operation)

static tusb_desc_device_t const desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = USB_BCD,

    // UAC1 defines class at Interface level (0x00 / 0x00 / 0x00)
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,

    .idVendor           = USB_VID,
    .idProduct          = USB_PID,
    .bcdDevice          = 0x0600,  // migry v6.0

    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,

    .bNumConfigurations = 0x01
};

_Static_assert(sizeof(desc_device) == 18U, "Device descriptor must be 18 bytes");

uint8_t const *tud_descriptor_device_cb(void) {
    return (uint8_t const *) &desc_device;
}

//--------------------------------------------------------------------+
// Configuration Descriptor (204 bytes)
//--------------------------------------------------------------------+
static uint8_t const desc_configuration[] = {
    // ----------------------------------------------------------------
    // Standard Configuration Descriptor (9 bytes) [0..8]
    // ----------------------------------------------------------------
    UAC1_LEN_STD_CONFIG,                // bLength = 9
    TUSB_DESC_CONFIGURATION,            // bDescriptorType = 0x02
    MIGRY_U16_LE(CONFIG_TOTAL_LEN),     // wTotalLength = 204 (0x00CC)
    ITF_NUM_TOTAL,                      // bNumInterfaces = 3
    0x01,                               // bConfigurationValue = 1
    0x00,                               // iConfiguration = 0
    0x80,                               // bmAttributes = Bus Powered
    250,                                // bMaxPower = 500 mA (250 * 2mA)

    // ----------------------------------------------------------------
    // Interface 0: Standard Audio Control (AC) Interface (9 bytes) [9..17]
    // ----------------------------------------------------------------
    UAC1_LEN_STD_IF,                    // bLength = 9
    TUSB_DESC_INTERFACE,                // bDescriptorType = 0x04
    ITF_NUM_AUDIO_CONTROL,              // bInterfaceNumber = 0
    0x00,                               // bAlternateSetting = 0
    0x00,                               // bNumEndpoints = 0
    TUSB_CLASS_AUDIO,                   // bInterfaceClass = 0x01 (Audio)
    AUDIO_SUBCLASS_CONTROL,             // bInterfaceSubClass = 0x01 (Audio Control)
    UAC1_INTF_PROTOCOL_NONE,            // bInterfaceProtocol = 0x00 (UAC 1.0)
    0x04,                               // iInterface = String #4

    // ----------------------------------------------------------------
    // Class-Specific AC Interface Header Descriptor (10 bytes) [18..27]
    // ----------------------------------------------------------------
    UAC1_LEN_CS_AC_HEADER(2),           // bLength = 10
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_HEADER,             // bDescriptorSubtype = 0x01 (HEADER)
    MIGRY_U16_LE(UAC1_BCD_ADC),         // bcdADC = 0x0100 (UAC 1.00)
    MIGRY_U16_LE(UAC1_CS_AC_TOTAL_LEN), // wTotalLength = 73 (0x0049)
    0x02,                               // bInCollection = 2 streaming interfaces
    ITF_NUM_AUDIO_STREAMING_OUT,        // baInterfaceNr(1) = 1 (AS OUT)
    ITF_NUM_AUDIO_STREAMING_IN,         // baInterfaceNr(2) = 2 (AS IN)

    // ----------------------------------------------------------------
    // Playback Topology (Host -> Device, 2ch OUT)
    // ----------------------------------------------------------------
    // SPK Input Terminal Descriptor (12 bytes) [28..39]
    UAC1_LEN_INPUT_TERMINAL,            // bLength = 12
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_INPUT_TERMINAL,     // bDescriptorSubtype = 0x02
    UAC1_ENTITY_SPK_INPUT_TERMINAL,     // bTerminalID = 1
    MIGRY_U16_LE(UAC1_TERM_USB_STREAMING), // wTerminalType = 0x0101 (USB Streaming)
    0x00,                               // bAssocTerminal = 0
    MIGRY_AUDIO_CHANNELS_OUT,           // bNrChannels = 2
    MIGRY_U16_LE(0x0003U),              // wChannelConfig = Left Front | Right Front
    0x00,                               // iChannelNames = 0
    0x00,                               // iTerminal = 0

    // SPK Feature Unit Descriptor (10 bytes) [40..49]
    UAC1_LEN_FEATURE_UNIT(2),           // bLength = 10
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_FEATURE_UNIT,       // bDescriptorSubtype = 0x06
    UAC1_ENTITY_SPK_FEATURE_UNIT,       // bUnitID = 2
    UAC1_ENTITY_SPK_INPUT_TERMINAL,     // bSourceID = 1
    0x01,                               // bControlSize = 1 byte per channel
    (UAC1_FU_CTRL_MUTE | UAC1_FU_CTRL_VOLUME), // bmaControls(0) Master: Mute + Vol
    UAC1_FU_CTRL_NONE,                  // bmaControls(1) Ch1
    UAC1_FU_CTRL_NONE,                  // bmaControls(2) Ch2
    0x00,                               // iFeature = 0

    // SPK Output Terminal Descriptor (9 bytes) [50..58]
    UAC1_LEN_OUTPUT_TERMINAL,           // bLength = 9
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_OUTPUT_TERMINAL,    // bDescriptorSubtype = 0x03
    UAC1_ENTITY_SPK_OUTPUT_TERMINAL,    // bTerminalID = 3
    MIGRY_U16_LE(UAC1_TERM_OUT_SPEAKER),// wTerminalType = 0x0301 (Speaker)
    0x00,                               // bAssocTerminal = 0
    UAC1_ENTITY_SPK_FEATURE_UNIT,       // bSourceID = 2
    0x00,                               // iTerminal = 0

    // ----------------------------------------------------------------
    // Capture Topology (Device -> Host, 3ch IN)
    // ----------------------------------------------------------------
    // MIC Input Terminal Descriptor (12 bytes) [59..70]
    UAC1_LEN_INPUT_TERMINAL,            // bLength = 12
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_INPUT_TERMINAL,     // bDescriptorSubtype = 0x02
    UAC1_ENTITY_MIC_INPUT_TERMINAL,     // bTerminalID = 4
    MIGRY_U16_LE(UAC1_TERM_IN_MICROPHONE), // wTerminalType = 0x0201 (Microphone)
    0x00,                               // bAssocTerminal = 0
    MIGRY_AUDIO_CHANNELS_IN,            // bNrChannels = 3
    MIGRY_U16_LE(0x0000U),              // wChannelConfig = 0x0000 (Non-predefined 3ch)
    0x00,                               // iChannelNames = 0
    0x00,                               // iTerminal = 0

    // MIC Feature Unit Descriptor (11 bytes) [71..81]
    UAC1_LEN_FEATURE_UNIT(3),           // bLength = 11
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_FEATURE_UNIT,       // bDescriptorSubtype = 0x06
    UAC1_ENTITY_MIC_FEATURE_UNIT,       // bUnitID = 5
    UAC1_ENTITY_MIC_INPUT_TERMINAL,     // bSourceID = 4
    0x01,                               // bControlSize = 1 byte per channel
    UAC1_FU_CTRL_MUTE,                  // bmaControls(0) Master: Mute
    UAC1_FU_CTRL_NONE,                  // bmaControls(1) Ch1
    UAC1_FU_CTRL_NONE,                  // bmaControls(2) Ch2
    UAC1_FU_CTRL_NONE,                  // bmaControls(3) Ch3
    0x00,                               // iFeature = 0

    // MIC Output Terminal Descriptor (9 bytes) [82..90]
    UAC1_LEN_OUTPUT_TERMINAL,           // bLength = 9
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AC_SUBTYPE_OUTPUT_TERMINAL,    // bDescriptorSubtype = 0x03
    UAC1_ENTITY_MIC_OUTPUT_TERMINAL,    // bTerminalID = 6
    MIGRY_U16_LE(UAC1_TERM_USB_STREAMING), // wTerminalType = 0x0101 (USB Streaming)
    0x00,                               // bAssocTerminal = 0
    UAC1_ENTITY_MIC_FEATURE_UNIT,       // bSourceID = 5
    0x00,                               // iTerminal = 0

    // ================================================================
    // Interface 1: Audio Streaming OUT (2ch 48kHz S24_3LE + Feedback)
    // ================================================================
    // Standard AS Interface Descriptor (Alt 0: Zero Bandwidth) (9 bytes) [91..99]
    UAC1_LEN_STD_IF,                    // bLength = 9
    TUSB_DESC_INTERFACE,                // bDescriptorType = 0x04
    ITF_NUM_AUDIO_STREAMING_OUT,        // bInterfaceNumber = 1
    0x00,                               // bAlternateSetting = 0
    0x00,                               // bNumEndpoints = 0
    TUSB_CLASS_AUDIO,                   // bInterfaceClass = 0x01
    AUDIO_SUBCLASS_STREAMING,           // bInterfaceSubClass = 0x02
    UAC1_INTF_PROTOCOL_NONE,            // bInterfaceProtocol = 0x00 (UAC 1.0)
    0x05,                               // iInterface = String #5

    // Standard AS Interface Descriptor (Alt 1: Active 2ch S24_3LE) (9 bytes) [100..108]
    UAC1_LEN_STD_IF,                    // bLength = 9
    TUSB_DESC_INTERFACE,                // bDescriptorType = 0x04
    ITF_NUM_AUDIO_STREAMING_OUT,        // bInterfaceNumber = 1
    0x01,                               // bAlternateSetting = 1
    0x02,                               // bNumEndpoints = 2 (Data OUT + Feedback IN)
    TUSB_CLASS_AUDIO,                   // bInterfaceClass = 0x01
    AUDIO_SUBCLASS_STREAMING,           // bInterfaceSubClass = 0x02
    UAC1_INTF_PROTOCOL_NONE,            // bInterfaceProtocol = 0x00 (UAC 1.0)
    0x05,                               // iInterface = String #5

    // Class-Specific AS Interface General Descriptor (7 bytes) [109..115]
    UAC1_LEN_CS_AS_GENERAL,             // bLength = 7
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AS_SUBTYPE_GENERAL,            // bDescriptorSubtype = 0x01
    UAC1_ENTITY_SPK_INPUT_TERMINAL,     // bTerminalLink = 1
    0x01,                               // bDelay = 1 frame
    MIGRY_U16_LE(UAC1_FORMAT_PCM),      // wFormatTag = 0x0001 (PCM)

    // Class-Specific AS Format Type I Descriptor (11 bytes) [116..126]
    UAC1_LEN_CS_AS_FORMAT_I(1),         // bLength = 11
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AS_SUBTYPE_FORMAT_TYPE,        // bDescriptorSubtype = 0x02
    UAC1_FORMAT_TYPE_I,                 // bFormatType = 1 (FORMAT_TYPE_I)
    MIGRY_AUDIO_CHANNELS_OUT,           // bNrChannels = 2
    MIGRY_AUDIO_BYTES_PER_SAMPLE,       // bSubframeSize = 3 (S24_3LE packed)
    MIGRY_AUDIO_BITS_PER_SAMPLE,        // bBitResolution = 24
    0x01,                               // bSamFreqType = 1 discrete frequency
    MIGRY_U24_LE(MIGRY_AUDIO_SAMPLE_RATE), // tSamFreq[0] = 48000 Hz (0x80, 0xBB, 0x00)

    // Standard AS Isochronous Audio Data Endpoint Descriptor (9 bytes) [127..135]
    UAC1_LEN_STD_AS_ISO_EP,             // bLength = 9
    TUSB_DESC_ENDPOINT,                 // bDescriptorType = 0x05
    EPNUM_AUDIO_OUT,                    // bEndpointAddress = 0x01 (EP1 OUT)
    UAC1_EP_ATTR_ISO_ASYNC,             // bmAttributes = 0x05 (Isoch | Asynchronous)
    MIGRY_U16_LE(MIGRY_AUDIO_EP_SZ_OUT),// wMaxPacketSize = 294 (288 nominal + 6 drift)
    0x01,                               // bInterval = 1 (1 ms)
    0x00,                               // bRefresh = 0
    EPNUM_AUDIO_FB,                     // bSynchAddress = 0x82 (Explicit Feedback EP)

    // Class-Specific AS Isochronous Audio Data Endpoint Descriptor (7 bytes) [136..142]
    UAC1_LEN_CS_AS_ISO_EP,              // bLength = 7
    UAC1_DESC_CS_ENDPOINT,              // bDescriptorType = 0x25
    UAC1_EP_SUBTYPE_GENERAL,            // bDescriptorSubtype = 0x01
    0x01,                               // bmAttributes = Bit 0: Sampling Frequency Ctrl
    0x00,                               // bLockDelayUnits = 0 (Undefined)
    MIGRY_U16_LE(0x0000U),              // wLockDelay = 0

    // Standard AS Isochronous Synch (Feedback) Endpoint Descriptor (9 bytes) [143..151]
    UAC1_LEN_STD_AS_SYNC_EP,            // bLength = 9
    TUSB_DESC_ENDPOINT,                 // bDescriptorType = 0x05
    EPNUM_AUDIO_FB,                     // bEndpointAddress = 0x82 (EP2 IN)
    UAC1_EP_ATTR_ISO_FEEDBACK,          // bmAttributes = 0x01 (Isoch Synch EP)
    MIGRY_U16_LE(MIGRY_AUDIO_EP_SZ_FB), // wMaxPacketSize = 3 (10.14 fixed-point)
    0x01,                               // bInterval = 1 (1 ms)
    UAC1_FB_REFRESH_POW2,               // bRefresh = 3 (2^3 = 8 ms)
    0x00,                               // bSynchAddress = 0x00

    // ================================================================
    // Interface 2: Audio Streaming IN (3ch 48kHz S24_3LE)
    // ================================================================
    // Standard AS Interface Descriptor (Alt 0: Zero Bandwidth) (9 bytes) [152..160]
    UAC1_LEN_STD_IF,                    // bLength = 9
    TUSB_DESC_INTERFACE,                // bDescriptorType = 0x04
    ITF_NUM_AUDIO_STREAMING_IN,         // bInterfaceNumber = 2
    0x00,                               // bAlternateSetting = 0
    0x00,                               // bNumEndpoints = 0
    TUSB_CLASS_AUDIO,                   // bInterfaceClass = 0x01
    AUDIO_SUBCLASS_STREAMING,           // bInterfaceSubClass = 0x02
    UAC1_INTF_PROTOCOL_NONE,            // bInterfaceProtocol = 0x00 (UAC 1.0)
    0x06,                               // iInterface = String #6

    // Standard AS Interface Descriptor (Alt 1: Active 3ch S24_3LE) (9 bytes) [161..169]
    UAC1_LEN_STD_IF,                    // bLength = 9
    TUSB_DESC_INTERFACE,                // bDescriptorType = 0x04
    ITF_NUM_AUDIO_STREAMING_IN,         // bInterfaceNumber = 2
    0x01,                               // bAlternateSetting = 1
    0x01,                               // bNumEndpoints = 1 (Data IN)
    TUSB_CLASS_AUDIO,                   // bInterfaceClass = 0x01
    AUDIO_SUBCLASS_STREAMING,           // bInterfaceSubClass = 0x02
    UAC1_INTF_PROTOCOL_NONE,            // bInterfaceProtocol = 0x00 (UAC 1.0)
    0x06,                               // iInterface = String #6

    // Class-Specific AS Interface General Descriptor (7 bytes) [170..176]
    UAC1_LEN_CS_AS_GENERAL,             // bLength = 7
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AS_SUBTYPE_GENERAL,            // bDescriptorSubtype = 0x01
    UAC1_ENTITY_MIC_OUTPUT_TERMINAL,    // bTerminalLink = 6
    0x01,                               // bDelay = 1 frame
    MIGRY_U16_LE(UAC1_FORMAT_PCM),      // wFormatTag = 0x0001 (PCM)

    // Class-Specific AS Format Type I Descriptor (11 bytes) [177..187]
    UAC1_LEN_CS_AS_FORMAT_I(1),         // bLength = 11
    UAC1_DESC_CS_INTERFACE,             // bDescriptorType = 0x24
    UAC1_AS_SUBTYPE_FORMAT_TYPE,        // bDescriptorSubtype = 0x02
    UAC1_FORMAT_TYPE_I,                 // bFormatType = 1 (FORMAT_TYPE_I)
    MIGRY_AUDIO_CHANNELS_IN,            // bNrChannels = 3
    MIGRY_AUDIO_BYTES_PER_SAMPLE,       // bSubframeSize = 3 (S24_3LE packed)
    MIGRY_AUDIO_BITS_PER_SAMPLE,        // bBitResolution = 24
    0x01,                               // bSamFreqType = 1 discrete frequency
    MIGRY_U24_LE(MIGRY_AUDIO_SAMPLE_RATE), // tSamFreq[0] = 48000 Hz (0x80, 0xBB, 0x00)

    // Standard AS Isochronous Audio Data Endpoint Descriptor (9 bytes) [188..196]
    UAC1_LEN_STD_AS_ISO_EP,             // bLength = 9
    TUSB_DESC_ENDPOINT,                 // bDescriptorType = 0x05
    EPNUM_AUDIO_IN,                     // bEndpointAddress = 0x81 (EP1 IN)
    UAC1_EP_ATTR_ISO_ASYNC,             // bmAttributes = 0x05 (Isoch | Asynchronous)
    MIGRY_U16_LE(MIGRY_AUDIO_EP_SZ_IN), // wMaxPacketSize = 441 (432 nominal + 9 drift)
    0x01,                               // bInterval = 1 (1 ms)
    0x00,                               // bRefresh = 0
    0x00,                               // bSynchAddress = 0x00

    // Class-Specific AS Isochronous Audio Data Endpoint Descriptor (7 bytes) [197..203]
    UAC1_LEN_CS_AS_ISO_EP,              // bLength = 7
    UAC1_DESC_CS_ENDPOINT,              // bDescriptorType = 0x25
    UAC1_EP_SUBTYPE_GENERAL,            // bDescriptorSubtype = 0x01
    0x01,                               // bmAttributes = Bit 0: Sampling Frequency Ctrl
    0x00,                               // bLockDelayUnits = 0 (Undefined)
    MIGRY_U16_LE(0x0000U),              // wLockDelay = 0
};

// Compile-time exact array size verification
_Static_assert(sizeof(desc_configuration) == CONFIG_TOTAL_LEN,
               "desc_configuration actual byte size != CONFIG_TOTAL_LEN");
_Static_assert(sizeof(desc_configuration) == 204U,
               "desc_configuration must be exactly 204 bytes");

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
    (void) index;
    return desc_configuration;
}

//--------------------------------------------------------------------+
// String Descriptors
//--------------------------------------------------------------------+
static char const * const string_desc_arr[] = {
    (const char[]) { 0x09, 0x04 },      // 0: Supported language = English (0x0409)
    "migry Audio",                      // 1: Manufacturer
    "migry",                            // 2: Product (matched by Pi ALSA / udev rules)
    "MIGRY-V60-MAIN-0001",              // 3: Serial Number
    "migry Audio Control",              // 4: AC Interface
    "migry 2ch Line OUT (S24_3LE)",     // 5: AS OUT Interface
    "migry 3ch Line IN (S24_3LE)",      // 6: AS IN Interface
};

static uint16_t _desc_str[32 + 1];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void) langid;
    size_t chr_count = 0;

    if (index == 0) {
        memcpy(&_desc_str[1], string_desc_arr[0], 2);
        chr_count = 1;
    } else {
        if (index >= (sizeof(string_desc_arr) / sizeof(string_desc_arr[0]))) {
            return NULL;
        }
        const char *str = string_desc_arr[index];
        chr_count = strlen(str);
        size_t const max_count = (sizeof(_desc_str) / sizeof(_desc_str[0])) - 1;
        if (chr_count > max_count) {
            chr_count = max_count;
        }
        for (size_t i = 0; i < chr_count; i++) {
            _desc_str[1 + i] = (uint16_t) str[i];
        }
    }

    // First uint16_t: length in bytes (low byte) + TUSB_DESC_STRING (high byte)
    _desc_str[0] = (uint16_t) (((uint16_t) TUSB_DESC_STRING << 8) | (2U * chr_count + 2U));
    return _desc_str;
}
