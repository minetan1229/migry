cmake_minimum_required(VERSION 3.13)

# Pull in Raspberry Pi Pico SDK (must be before project())
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(migry_uac1_test C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Target board: Waveshare RP2040-Zero (falls back to standard pico if not specified)
if(NOT PICO_BOARD)
    set(PICO_BOARD waveshare_rp2040_zero)
endif()

pico_sdk_init()

# Verify TinyUSB >= 0.20.0 (required for UAC 1.0 device support)
if(NOT DEFINED PICO_TINYUSB_PATH)
    message(STATUS "PICO_TINYUSB_PATH is not set; using Pico SDK bundled TinyUSB. "
                   "If compilation fails with a TinyUSB version error, pass -DPICO_TINYUSB_PATH=<path-to-tinyusb>=0.20.0")
endif()

add_executable(migry_uac1_test
    main.c
    usb_descriptors.c
)

# Make sure TinyUSB can locate tusb_config.h in this directory
target_include_directories(migry_uac1_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
)

target_link_libraries(migry_uac1_test PRIVATE
    pico_stdlib
    hardware_uart
    hardware_gpio
    hardware_timer
    tinyusb_device
    tinyusb_board
    m
)

# UART0 (GP0/GP1, 460800 bps) for 1-second telemetry; disable USB CDC stdio
# so USB Full-Speed is dedicated exclusively to UAC1 3in/2out streaming.
pico_enable_stdio_uart(migry_uac1_test 1)
pico_enable_stdio_usb(migry_uac1_test 0)

target_compile_definitions(migry_uac1_test PRIVATE
    PICO_DEFAULT_UART=0
    PICO_DEFAULT_UART_TX_PIN=0
    PICO_DEFAULT_UART_RX_PIN=1
    PICO_DEFAULT_UART_BAUD_RATE=460800
    CFG_TUSB_MCU=OPT_MCU_RP2040
)

# Enable strict warnings for early catch of descriptor / integer issues
target_compile_options(migry_uac1_test PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
)

# Generate .uf2, .bin, .hex, .dis outputs
pico_add_extra_outputs(migry_uac1_test)
