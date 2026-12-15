cmake_minimum_required(VERSION 3.13)

# Pull in Raspberry Pi Pico SDK (expects PICO_SDK_PATH environment variable)
include(pico_sdk_import.cmake)

project(migry_rp2040_main C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Target Waveshare RP2040-Zero (standard 2MB QSPI flash, RP2040)
set(PICO_BOARD pico CACHE STRING "Board type")

pico_sdk_init()

# Verify TinyUSB >= 0.20.0 (required for UAC 1.0 device support)
if(NOT DEFINED PICO_TINYUSB_PATH)
    message(STATUS "PICO_TINYUSB_PATH is not set; using Pico SDK bundled TinyUSB. "
                   "If compilation fails with a TinyUSB version error, pass -DPICO_TINYUSB_PATH=<path-to-tinyusb>=0.20.0")
endif()

add_executable(migry_rp2040_main
    src/main.c
    src/usb_descriptors.c
    src/i2s_audio.c
    src/cobs_uart.c
    src/mcp23017_io.c
    src/led_strip.c
    src/ips_display.c
)

# Generate PIO headers from PIO assembly
pico_generate_pio_header(migry_rp2040_main ${CMAKE_CURRENT_LIST_DIR}/pio/i2s_slave.pio)
pico_generate_pio_header(migry_rp2040_main ${CMAKE_CURRENT_LIST_DIR}/pio/led_strip.pio)

target_include_directories(migry_rp2040_main PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${CMAKE_CURRENT_LIST_DIR}/src
)

# Strict C compiler warnings
target_compile_options(migry_rp2040_main PRIVATE
    -Wall
    -Wextra
    -Werror
    -Wno-unused-parameter
)

# USB is dedicated to UAC1 3in/2out Audio; UART0 is dedicated to 460800bps COBS binary protocol.
# Disable both stdio backends so debug text never corrupts USB or UART0 frames.
pico_enable_stdio_usb(migry_rp2040_main 0)
pico_enable_stdio_uart(migry_rp2040_main 0)

target_link_libraries(migry_rp2040_main PRIVATE
    pico_stdlib
    pico_multicore
    hardware_pio
    hardware_dma
    hardware_i2c
    hardware_spi
    hardware_pwm
    hardware_uart
    hardware_sync
    tinyusb_device
    tinyusb_board
)

# Generate .uf2 / .bin / .hex / .map outputs
pico_add_extra_outputs(migry_rp2040_main)
