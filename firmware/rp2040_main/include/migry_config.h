/*
 * migry v6.0 - RP2040-Zero Main Firmware
 * Hardware Pin Map & System Constants (migry_config.h)
 *
 * Single source of truth for all locked RP2040-Zero GPIO pins, MCP23017 bit
 * assignments, and audio/bus constants.
 *
 * Authoritative reference:
 *   docs/WIRING_NETLIST.md (v6.0-rev1, Step 2 Electrical Audit PASS)
 *   docs/REQUIREMENTS.md   (v6.0-rev2)
 *   docs/PROTOCOL.md       (v6.0-rev1)
 *
 * IMPORTANT: RP2040-Zero uses side 20 pins ONLY (GP0..GP15, GP26..GP29).
 *            Bottom SMD pads (GP16..GP25) are intentionally unused.
 */

#ifndef MIGRY_CONFIG_H_
#define MIGRY_CONFIG_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

//--------------------------------------------------------------------+
// Firmware Identity (PROTOCOL.md §3.2: upper nibble=Major, lower=Minor)
//--------------------------------------------------------------------+
#define MIGRY_FW_VERSION            0x10U   // v1.0

//--------------------------------------------------------------------+
// UART0: Pi 4B <-> RP2040 COBS Control & Telemetry (WIRING_NETLIST §4.1)
//   GP0 -> 47 ohm -> Pi Pin 10 (GPIO15 / RXD)
//   GP1 <- 47 ohm <- Pi Pin 8  (GPIO14 / TXD)
//--------------------------------------------------------------------+
#define MIGRY_PIN_UART_TX           0U      // GP0 (UART0_TX)
#define MIGRY_PIN_UART_RX           1U      // GP1 (UART0_RX)
#define MIGRY_UART_BAUD             460800U // 460800 bps, 8N1

//--------------------------------------------------------------------+
// Spare GPIO (WIRING_NETLIST §4.1)
//--------------------------------------------------------------------+
#define MIGRY_PIN_SPARE_GP2         2U      // GP2 (Test pad / future INT or CS)

//--------------------------------------------------------------------+
// PIO0: I2S Slave Audio Bus (WIRING_NETLIST §3.2 & §4.1)
//   Clocked externally by Board 1 PCM1808 #1 (256fs Master):
//     BCK  = 3.072 MHz (64fs), LRCK = 48 kHz (fs), Standard I2S (1-BCK delay)
//     DIN1 = PCM1808 #1 DOUT (CH1=Left, CH2=Right)
//     DIN2 = PCM1808 #2 DOUT (CH3=Left, Right=VREF_2V5 ignored)
//     DOUT = PCM5102A DIN    (Line/HP Out Left & Right)
//--------------------------------------------------------------------+
#define MIGRY_PIN_I2S_BCK           3U      // GP3 (J_SIG Pin 1)
#define MIGRY_PIN_I2S_LRCK          4U      // GP4 (J_SIG Pin 3)
#define MIGRY_PIN_I2S_DIN1          5U      // GP5 (J_SIG Pin 5, CH1/CH2)
#define MIGRY_PIN_I2S_DIN2          6U      // GP6 (J_SIG Pin 7, CH3)
#define MIGRY_PIN_I2S_DOUT          7U      // GP7 (J_SIG Pin 9, DAC)

// PIO0 state machine assignments
#define MIGRY_PIO_I2S_SM_RX1        0U      // SM0: DIN1 (CH1/CH2)
#define MIGRY_PIO_I2S_SM_RX2        1U      // SM1: DIN2 (CH3)
#define MIGRY_PIO_I2S_SM_TX         2U      // SM2: DOUT (DAC L/R)

//--------------------------------------------------------------------+
// I2C0: MCP23017 I/O Expander (WIRING_NETLIST §4.1 & §4.2)
//   4.7k pull-ups to 3V3_D, A0=A1=A2=DGND -> 7-bit address 0x20
//--------------------------------------------------------------------+
#define MIGRY_PIN_I2C_SDA           8U      // GP8 (I2C0_SDA -> MCP23017 Pin 13)
#define MIGRY_PIN_I2C_SCL           9U      // GP9 (I2C0_SCL -> MCP23017 Pin 12)
#define MIGRY_I2C_BAUD              400000U // 400 kHz Fast Mode
#define MIGRY_MCP23017_ADDR         0x20U   // 7-bit I2C address

// MCP23017 Rev.D Errata-Safe Pin Mapping (GPA7/GPB7 NEVER used as inputs)
// Port A: GPA0..GPA6 = SW1..SW7 inputs (PU), GPA7 = CTRL_PAD1 output
#define MIGRY_MCP_GPA_SW_MASK       0x7FU   // Bits 0..6: SW1..SW7 inputs
#define MIGRY_MCP_GPA_PAD1_BIT      7U      // GPA7: CTRL_PAD1 (J_SIG Pin 13)
// Port B: GPB0 = SW8 input, GPB1 = REC input, GPB2..5 = outputs, GPB6..7 = unused out L
#define MIGRY_MCP_GPB_SW8_BIT       0U      // GPB0: SW8 input
#define MIGRY_MCP_GPB_REC_BIT       1U      // GPB1: SW_REC input
#define MIGRY_MCP_GPB_PAD2_BIT      2U      // GPB2: CTRL_PAD2 (J_SIG Pin 14)
#define MIGRY_MCP_GPB_PAD3_BIT      3U      // GPB3: CTRL_PAD3 (J_SIG Pin 15)
#define MIGRY_MCP_GPB_RELAY_BIT     4U      // GPB4: CTRL_RELAY (J_SIG Pin 11)
#define MIGRY_MCP_GPB_XSMT_BIT      5U      // GPB5: CTRL_XSMT  (J_SIG Pin 12)

//--------------------------------------------------------------------+
// SPI1: 2.0" IPS Display ST7789 (WIRING_NETLIST §4.1 & §5)
//   Note: Per WIRING_NETLIST.md §4.1, ST7789 CS is tied directly to DGND
//         (single SPI1 device) and GP13 drives IPS_RES (hardware reset).
//         MIGRY_PIN_IPS_CS is provided as a compatibility alias for GP13.
//--------------------------------------------------------------------+
#define MIGRY_PIN_IPS_SCK           10U     // GP10 (SPI1 SCK  -> ST7789 SCL)
#define MIGRY_PIN_IPS_MOSI          11U     // GP11 (SPI1 MOSI -> ST7789 SDA)
#define MIGRY_PIN_IPS_DC            12U     // GP12 (GPIO OUT  -> ST7789 DC)
#define MIGRY_PIN_IPS_RES           13U     // GP13 (GPIO OUT  -> ST7789 RES; CS=DGND)
#define MIGRY_PIN_IPS_CS            13U     // Alias for GP13 (hardware CS tied to DGND)
#define MIGRY_PIN_IPS_BL            14U     // GP14 (PWM OUT   -> ST7789 BLK)
#define MIGRY_PIN_IPS_BLK           14U     // Alias for GP14

//--------------------------------------------------------------------+
// PIO1: 37x WS2812B Addressable LED Strip (WIRING_NETLIST §4.1)
//   GP15 -> 74AHCT1G125 (5V_D) -> 330 ohm -> 37x WS2812B DIN
//   Layout: 24 outer ring + 8 footswitch + 4 PAD/REC + 1 L/R = 37 LEDs
//--------------------------------------------------------------------+
#define MIGRY_PIN_LED_DATA          15U     // GP15 (PIO1 WS2812B)
#define MIGRY_LED_COUNT             37U

//--------------------------------------------------------------------+
// Spare ADC Pins (Phase 3 Expression Pedal / External Knobs)
//--------------------------------------------------------------------+
#define MIGRY_PIN_SPARE_ADC0        26U     // GP26 (ADC0)
#define MIGRY_PIN_SPARE_ADC1        27U     // GP27 (ADC1)
#define MIGRY_PIN_SPARE_ADC2        28U     // GP28 (ADC2)
#define MIGRY_PIN_SPARE_ADC3        29U     // GP29 (ADC3)

//--------------------------------------------------------------------+
// Audio Format Constants (48 kHz, 24-bit packed S24_3LE, 3in / 2out)
//--------------------------------------------------------------------+
#define MIGRY_SAMPLE_RATE           48000U
#define MIGRY_IN_CHANNELS           3U
#define MIGRY_OUT_CHANNELS          2U
#define MIGRY_BYTES_PER_SAMPLE      3U
#define MIGRY_BITS_PER_SAMPLE       24U

#define MIGRY_FRAMES_PER_MS         (MIGRY_SAMPLE_RATE / 1000U)  // 48 frames/ms
#define MIGRY_IN_FRAME_BYTES        (MIGRY_IN_CHANNELS * MIGRY_BYTES_PER_SAMPLE)   // 9 B/frame
#define MIGRY_OUT_FRAME_BYTES       (MIGRY_OUT_CHANNELS * MIGRY_BYTES_PER_SAMPLE)  // 6 B/frame

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_CONFIG_H_ */
