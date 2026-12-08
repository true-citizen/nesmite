# The boards' firmware (see CMakePresets.json): installed in flash, where mite_loader starts it at
# power-up, or driven over SWD by scripts/device.py to measure and test it.

# The C sources (Pico SDK, TinyUSB, FatFs) don't run in the emulation loop: optimize them for size.
add_compile_options($<$<AND:$<COMPILE_LANGUAGE:C>,$<NOT:$<CONFIG:Debug>>>:-Os>)
# No build date in the binary info, so that the same source builds the same image on any day
add_compile_definitions(PICO_NO_BI_PROGRAM_BUILD_DATE=1)

#
# Options
#

# The video output, by default the board's, if it has one (board.cmake)
set(MITE_VIDEO_OUTPUT ${MITE_DEFAULT_VIDEO_OUTPUT} CACHE STRING "The video output: hdmi, composite or lcd")
set_property(CACHE MITE_VIDEO_OUTPUT PROPERTY STRINGS hdmi composite lcd)
if (NOT MITE_VIDEO_OUTPUT MATCHES "^(hdmi|composite|lcd)$")
    message(FATAL_ERROR "Please set the video output: -DMITE_VIDEO_OUTPUT=[hdmi|composite|lcd]")
endif ()
# The first GPIO of each video output in a board file
set(hdmi_gpios MITE_HDMI_LANE_GPIOS)
set(composite_gpios MITE_COMPOSITE_GPIO_BASE)
set(lcd_gpios MITE_LCD_GPIOS)
if (NOT DEFINED ${${MITE_VIDEO_OUTPUT}_gpios})
    message(FATAL_ERROR "The ${MITE_VIDEO_OUTPUT} output needs ${${MITE_VIDEO_OUTPUT}_gpios}, which the board file doesn't set (${MITE_BOARD_FILE})")
endif ()

# USB gamepads on the PIO-USB port, which takes the chip's last PIO, so that the USB port can power
# the board. TinyUSB drives one port only.
option(MITE_PIO_USB "USB gamepads on the board's PIO-USB port instead of its USB port" OFF)
if (MITE_PIO_USB AND NOT DEFINED MITE_PIO_USB_GPIO)
    message(FATAL_ERROR "MITE_PIO_USB needs a board with MITE_PIO_USB_GPIO (${MITE_BOARD_FILE})")
endif ()

# The audio outputs offered: HDMI with HDMI video, I2S and PWM if the board wires them. Not with HDMI
# video on MITE_HDMI_AUDIO_ONLY boards.
set(hdmi_video OFF)
if (MITE_VIDEO_OUTPUT STREQUAL "hdmi")
    set(hdmi_video ON)
endif ()
set(audio_i2s OFF)
set(audio_pwm OFF)
if (NOT (hdmi_video AND MITE_HDMI_AUDIO_ONLY))
    if (DEFINED MITE_I2S_DATA_GPIO)
        set(audio_i2s ON)
    endif ()
    if (DEFINED MITE_PWM_AUDIO_GPIOS)
        set(audio_pwm ON)
    endif ()
endif ()
if (NOT (hdmi_video OR audio_i2s OR audio_pwm))
    message(FATAL_ERROR "The ${MITE_VIDEO_OUTPUT} output needs I2S or PWM audio, which the board file doesn't set (${MITE_BOARD_FILE})")
endif ()

# HDMI from the RP2350's HSTX if the board wires it to the HSTX GPIOs (12-19), or else from the PIO.
# The HSTX can also send 1280x720, which the menu offers.
set(hdmi_hstx OFF)
if (MITE_VIDEO_OUTPUT STREQUAL "hdmi" AND NOT PICO_RP2040)
    set(hdmi_hstx ON)
    foreach (gpio IN LISTS MITE_HDMI_LANE_GPIOS MITE_HDMI_CLOCK_GPIO)
        if (gpio LESS 12 OR gpio GREATER 18) # P, then N on the next GPIO
            set(hdmi_hstx OFF)
        endif ()
    endforeach ()
endif ()

# The LCD module, which the firmware can't identify: its controller, its colors, and the panel line of
# the picture top (0 for 240x240 glass, 40 to center the picture on 240x320)
if (MITE_VIDEO_OUTPUT STREQUAL "lcd")
    set(MITE_LCD_CONTROLLER ili9341 CACHE STRING "The LCD controller: ili9341 or st7789")
    set_property(CACHE MITE_LCD_CONTROLLER PROPERTY STRINGS ili9341 st7789)
    option(MITE_LCD_INVERT_COLORS "Invert the LCD colors" OFF)
    option(MITE_LCD_SWAP_RED_BLUE "Swap red and blue on the LCD" OFF)
    set(MITE_LCD_OFFSET_TOP 0 CACHE STRING "The LCD panel line of the picture top, 0 to 80")
    if (NOT MITE_LCD_CONTROLLER MATCHES "^(ili9341|st7789)$")
        message(FATAL_ERROR "MITE_LCD_CONTROLLER is ili9341 or st7789")
    endif ()
    if (NOT MITE_LCD_OFFSET_TOP MATCHES "^[0-9]+$" OR MITE_LCD_OFFSET_TOP GREATER 80)
        message(FATAL_ERROR "MITE_LCD_OFFSET_TOP is the LCD panel line of the picture top, 0 to 80")
    endif ()
    string(TOUPPER ${MITE_LCD_CONTROLLER} lcd_controller)
    set(lcd_definitions
        MITE_LCD_CONTROLLER=${lcd_controller}
        MITE_LCD_INVERT_COLORS=$<BOOL:${MITE_LCD_INVERT_COLORS}>
        MITE_LCD_SWAP_RED_BLUE=$<BOOL:${MITE_LCD_SWAP_RED_BLUE}>
        MITE_LCD_OFFSET_TOP=${MITE_LCD_OFFSET_TOP})
endif ()

# A debug aid: composite video lights the LED in front of the light gun's lens, as a CRT would
option(MITE_LIGHT_GUN_LED "Light the board's light gun test LED as a CRT would (composite video)" OFF)
if (MITE_LIGHT_GUN_LED AND NOT (DEFINED MITE_LIGHT_GUN_TEST_LED_GPIO AND MITE_VIDEO_OUTPUT STREQUAL "composite"))
    message(FATAL_ERROR "MITE_LIGHT_GUN_LED needs composite video and a board with MITE_LIGHT_GUN_TEST_LED_GPIO")
endif ()

# For pico-bootLoader (github.com/PicoPlus-devel/pico-bootLoader), which keeps the flash's first 512 KiB
option(MITE_PICO_BOOTLOADER "For pico-bootLoader: the flash layout starts after its 512 KiB" OFF)
if (MITE_PICO_BOOTLOADER AND NOT PICO_PLATFORM MATCHES "^rp2350(-arm-s)?$")
    message(FATAL_ERROR "MITE_PICO_BOOTLOADER needs an RP2350's ARM cores: pico-bootLoader starts nothing else")
endif ()
if (MITE_PICO_BOOTLOADER)
    set(flash_offset 0x80000)
else ()
    set(flash_offset 0)
endif ()

# For a board wired only to its probe's reset: two resets in a row start BOOTSEL, at the cost of a pause at
# every start (scripts/usb_flash.py)
option(MITE_BOOTSEL_VIA_DOUBLE_RESET "Two resets in a row start BOOTSEL" OFF)

if (NOT hdmi_video)
    set(video_output ${MITE_VIDEO_OUTPUT})
elseif (hdmi_hstx)
    set(video_output hdmi_hstx)
else ()
    set(video_output hdmi_pio)
endif ()

mite_board_definitions(board_definitions)

# Bluetooth gamepads on boards with a CYW43439 wireless chip
set(bluetooth ${PICO_CYW43_SUPPORTED})
if (bluetooth AND MITE_PIO_USB AND PICO_RP2040)
    message(FATAL_ERROR "On the RP2040, Bluetooth leaves no RAM for PIO-USB (${MITE_BUILD})")
endif ()

target_compile_definitions(mite_features INTERFACE
    MITE_FEATURE_CRT_SIMULATION=0
    MITE_FEATURE_COMPOSITE_VIDEO=$<STREQUAL:${MITE_VIDEO_OUTPUT},composite>
    MITE_FEATURE_LCD_VIDEO=$<STREQUAL:${MITE_VIDEO_OUTPUT},lcd>
    MITE_FEATURE_AUDIO_HDMI=$<BOOL:${hdmi_video}>
    MITE_FEATURE_AUDIO_I2S=$<BOOL:${audio_i2s}>
    MITE_FEATURE_AUDIO_PWM=$<BOOL:${audio_pwm}>
    # The RP2040's core 1 has no time to encode each line twice, dimmed
    MITE_FEATURE_DIMMED_SCANLINES=$<NOT:$<BOOL:${PICO_RP2040}>>
    MITE_FEATURE_HDMI_720P=$<BOOL:${hdmi_hstx}>
    MITE_FEATURE_PICO_BOOTLOADER=$<BOOL:${MITE_PICO_BOOTLOADER}>
    MITE_FEATURE_BLUETOOTH=$<BOOL:${bluetooth}>)

#
# The firmware
#

add_executable(mite_pico
    ../common/audio/time_stretch.cpp
    ../common/input/gamepad_input.cpp
    ../common/storage/data_files.cpp
    ../common/storage/fds.cpp
    ../common/storage/io.cpp
    ../common/storage/nes20_db.cpp
    ../common/storage/rom_folder.cpp
    ../common/frontend.cpp
    ../mcu/audio/audio_queue.cpp
    ../mcu/audio/audio_stream.cpp
    ../mcu/input/gamepad_hid.cpp
    ../mcu/input/hid_report.cpp
    ../mcu/input/gamepad_xbox.cpp
    ../mcu/storage/rom_cache.cpp
    ../mcu/storage/storage.cpp
    ../mcu/video/fast_forward.cpp
    ../mcu/video/output.cpp
    audio/audio_output.cpp
    input/gamepad.cpp
    input/nes_gamepad.cpp
    storage/flash.cpp
    storage/psram.cpp
    storage/sd_card.cpp
    video/${video_output}.cpp
    board.cpp
    cycle_counter.cpp
    host_link.cpp
    main.cpp
    mapper_code.cpp)

if (video_output MATCHES "^(composite|hdmi_pio)$")
    pico_generate_pio_header(mite_pico ${CMAKE_CURRENT_LIST_DIR}/video/${video_output}.pio)
endif ()
if (audio_i2s)
    pico_generate_pio_header(mite_pico ${CMAKE_CURRENT_LIST_DIR}/audio/audio_i2s.pio)
    if (DEFINED MITE_TLV320_GPIOS)
        target_link_libraries(mite_pico PRIVATE hardware_i2c)
    endif ()
endif ()

# FatFs, configured by ffconf.h (mcu/storage/), built as it comes
set(fatfs_dir ${PROJECT_SOURCE_DIR}/third_party/fatfs)
target_sources(mite_pico PRIVATE ${fatfs_dir}/ff.c ${fatfs_dir}/ffunicode.c)
target_include_directories(mite_pico PRIVATE ${fatfs_dir})

# Pico-PIO-USB, adapted (see its README.md), under TinyUSB's driver for it
if (MITE_PIO_USB)
    set(pio_usb_dir ${PROJECT_SOURCE_DIR}/third_party/pico_pio_usb)
    target_sources(mite_pico PRIVATE ${pio_usb_dir}/pio_usb.c ${pio_usb_dir}/pio_usb_host.c ${pio_usb_dir}/usb_crc.c
        ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c)
    target_include_directories(mite_pico PRIVATE ${pio_usb_dir})
    pico_generate_pio_header(mite_pico ${pio_usb_dir}/usb_tx.pio)
    pico_generate_pio_header(mite_pico ${pio_usb_dir}/usb_rx.pio)
    target_compile_definitions(mite_pico PRIVATE MITE_PIO_USB PIO_USB_USE_TINYUSB)
endif ()

target_include_directories(mite_pico PRIVATE ../mcu/input ../mcu/storage) # tusb_config.h, ffconf.h
target_compile_definitions(mite_pico PRIVATE
    ${board_definitions}
    ${lcd_definitions}
    MITE_FLASH_OFFSET=${flash_offset}
    $<$<BOOL:${MITE_LIGHT_GUN_LED}>:MITE_LIGHT_GUN_LED>
    # The SDK's panics format their message (e.g. which DMA channel), with the printf the logs link anyway
    PICO_PRINTF_ALWAYS_INCLUDED=1
    # Core 0 may handle a Bluetooth event deep in the emulator, when the game reads the controllers,
    # with an interrupt on top. Core 1 needs little stack (384 bytes on the RP2040, 376 on the RP2350
    # at most), and shares scratch X with its code and the DMA's data.
    PICO_STACK_SIZE=0xC00
    PICO_CORE1_STACK_SIZE=0x200
    # Nothing allocates
    PICO_CXX_DISABLE_ALLOCATION_OVERRIDES=1
    PICO_HEAP_SIZE=0)

target_link_libraries(mite_pico PRIVATE
    mite::emu
    mite::ui
    mite::base
    mite::options
    mite::features
    mite::warnings
    hardware_adc
    hardware_dma
    hardware_pio
    hardware_pwm
    hardware_spi
    hardware_vreg
    hardware_xip_cache
    pico_multicore
    pico_stdlib
    tinyusb_host)

# Logs and errors only format integers and strings. Nothing uses floating point either, but the RP2350
# keeps its float runtime: without it, the SDK compiles everything with -msoft-float, which changes the
# generated code.
if (PICO_RP2040)
    pico_minimize_runtime(mite_pico INCLUDE PRINTF PRINTF_MINIMAL PANIC)
else ()
    pico_minimize_runtime(mite_pico INCLUDE PRINTF PRINTF_MINIMAL PANIC FLOAT DOUBLE)
endif ()
# No libstdc++: its functions that throw (string_view::substr, array::at) drag in the exception
# machinery and the demangler, even with -fno-exceptions. This makes them a link error.
target_link_options(mite_pico PRIVATE -nostdlib++)
# Bluetooth gamepads through BTstack and the SDK CYW43 driver, without its glue to the async context
# and its transport, which input/cyw43_hci.cpp replaces. The chip firmware gets the 256 KiB below the
# SDK board flash end, or below what another program keeps there (storage/image.hpp).
if (bluetooth)
    set(flash_reserved_end 0)
    if (DEFINED MITE_FLASH_RESERVED_END)
        set(flash_reserved_end ${MITE_FLASH_RESERVED_END})
    endif ()
    math(EXPR wireless_firmware_base "0x10000000 + ${PICO_FLASH_SIZE_BYTES} - ${flash_reserved_end} - 0x40000"
        OUTPUT_FORMAT HEXADECIMAL)
    # BLE HID host, without pico_btstack_ble servers and LE device DBs (bluetooth.cpp has its own)
    target_sources(mite_pico PRIVATE input/bluetooth.cpp input/cyw43_hci.cpp
        ${PICO_BTSTACK_PATH}/platform/embedded/btstack_run_loop_embedded.c
        ${PICO_BTSTACK_PATH}/src/ble/att_dispatch.c ${PICO_BTSTACK_PATH}/src/ble/gatt_client.c
        ${PICO_BTSTACK_PATH}/src/ble/gatt_service_client.c ${PICO_BTSTACK_PATH}/src/ble/sm.c
        ${PICO_BTSTACK_PATH}/src/ble/gatt-service/hids_host.c
        ${PICO_BTSTACK_PATH}/src/ble/gatt-service/device_information_service_client.c
        ${PICO_BTSTACK_PATH}/src/hci_event_builder.c
        ${PICO_SDK_PATH}/src/rp2_common/pico_cyw43_driver/btstack_chipset_cyw43.c)
    target_include_directories(mite_pico PRIVATE input) # btstack_config.h
    target_compile_definitions(mite_pico PRIVATE MITE_WIRELESS_FIRMWARE_BASE=${wireless_firmware_base} CYW43_LWIP=0
        CYW43_PIO_CLOCK_DIV_DYNAMIC=1)
    # Downloading the Bluetooth firmware allocates, but the firmware has no heap
    set_source_files_properties(${PICO_SDK_PATH}/src/rp2_common/pico_cyw43_driver/cybt_shared_bus/cybt_shared_bus.c
        PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/input/cyw43_heap.h")
    target_link_libraries(mite_pico PRIVATE pico_cyw43_driver_headers cyw43_driver_picow pico_btstack_base
        pico_btstack_ble_headers pico_btstack_classic pico_btstack_hci_transport_cyw43_headers pico_unique_id)
else ()
    set(wireless_firmware_base 0x10000000) # nothing linked there
endif ()
pico_set_linker_script_var(mite_pico MITE_WIRELESS_FIRMWARE_BASE ${wireless_firmware_base})

pico_enable_stdio_rtt(mite_pico 1)
pico_enable_stdio_uart(mite_pico 0)
pico_enable_stdio_usb(mite_pico 0)

# The banks each part of the firmware uses: on the RP2350, code (and cold data) in SRAM0-3, data and
# core 0's stack in SRAM4-7; on the RP2040, SRAM0-3 unstriped, a bank for the HDMI output data and
# core 0's stack on top. Scratch X spans both scratch banks (SRAM8-9, SRAM4-5) for core 1 and the
# DMA, its stack on top.
pico_set_binary_type(mite_pico no_flash)
if (PICO_RP2040)
    pico_set_linker_script_var(mite_pico RAM_ORIGIN 0x21000000)
    pico_set_linker_script_var(mite_pico SCRATCH_Y_ORIGIN 0x20042000)
else ()
    pico_set_linker_script_var(mite_pico SCRATCH_Y_ORIGIN 0x20082000)
endif ()
pico_set_linker_script_var(mite_pico SCRATCH_X_LENGTH 0x2000)
pico_set_linker_script_var(mite_pico SCRATCH_Y_LENGTH 0)
pico_set_linker_script_var(mite_pico MITE_FLASH_OFFSET ${flash_offset})
pico_add_linker_script_override_path(mite_pico ${CMAKE_CURRENT_LIST_DIR}/ld/sdk_overrides/${PICO_CHIP} GLOB_FILES)
pico_add_linker_script_override_path(mite_pico ${CMAKE_CURRENT_LIST_DIR}/ld/sdk_overrides/common GLOB_FILES)
pico_add_linker_script_override_path(mite_pico ${CMAKE_CURRENT_LIST_DIR}/ld GLOB_FILES)
pico_add_map_output(mite_pico)

# Sections per function and variable for the mappers, which the linker picks by name, vtables
# included. Their code is left out of LTO, as -fdata-sections there would apply to the whole
# program and disable section anchors. It's not folded with identical code, which may sit in
# another group.
set_source_files_properties(${PROJECT_SOURCE_DIR}/src/emu/mapper/mapper.cpp
    ${PROJECT_SOURCE_DIR}/src/emu/mapper/basic_mapper.cpp TARGET_DIRECTORY mite_emu
    PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:-fno-lto;-ffunction-sections;-fdata-sections;-fno-ipa-icf>")

# Fails if a mapper function or vtable sits outside the group its name selects (not grouped in
# Debug), if core 1 code calls outside scratch X, into core 0 banks, if interrupt code calls flash,
# or if the linker scripts no longer fit the third-party code they name
if (NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET mite_pico POST_BUILD
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/pico/check_mapper_groups.py ${CMAKE_OBJDUMP}
            $<TARGET_FILE:mite_pico> ${CMAKE_CURRENT_LIST_DIR}/ld/mite_cold_text.incl
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/pico/check_core1_calls.py ${CMAKE_OBJDUMP}
            $<TARGET_FILE:mite_pico>
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/pico/check_irq_calls.py ${CMAKE_OBJDUMP}
            $<TARGET_FILE:mite_pico> $<TARGET_FILE:mite_pico>.map
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/pico/check_linker_lists.py $<TARGET_FILE:mite_pico>.map
            ${CMAKE_CURRENT_LIST_DIR}/ld ${PICO_SDK_PATH}
        VERBATIM)
endif ()

#
# The loader
#

# Starts the firmware installed in flash (image.hpp) at power-up: `device.py install` writes it to the
# flash's start, with the firmware.
add_executable(mite_loader ${PROJECT_SOURCE_DIR}/src/base/crc32.cpp loader.cpp)
target_include_directories(mite_loader PRIVATE ${PROJECT_SOURCE_DIR}/src)
# Its stack is the only RAM the firmware's image must leave alone (see loader.cpp)
target_compile_definitions(mite_loader PRIVATE PICO_STACK_SIZE=0x400 PICO_TIME_DEFAULT_ALARM_POOL_DISABLED=1
    MITE_FLASH_OFFSET=${flash_offset})
# At the flash layout's start, within its area there
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/mite_loader_ld/pico_flash_region.ld
    CONTENT "FLASH(rx) : ORIGIN = 0x10000000 + ${flash_offset}, LENGTH = 8K\n")
pico_add_linker_script_override_path(mite_loader ${CMAKE_CURRENT_BINARY_DIR}/mite_loader_ld FILES pico_flash_region.ld)
# The name pico-bootLoader lists it by
pico_set_program_name(mite_loader picoNESmite)
target_link_libraries(mite_loader PRIVATE
    mite::warnings
    hardware_irq
    pico_stdlib
    $<$<BOOL:${MITE_BOOTSEL_VIA_DOUBLE_RESET}>:pico_bootsel_via_double_reset>)
pico_minimize_runtime(mite_loader)
pico_enable_stdio_uart(mite_loader 0)
pico_add_bin_output(mite_loader)

# mite.uf2, built on request: the loader, the firmware and the DB, for a board started with BOOTSEL held
add_custom_target(mite_uf2
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/make_uf2.py ${PROJECT_BINARY_DIR}
    BYPRODUCTS ${PROJECT_BINARY_DIR}/mite.uf2
    VERBATIM)
add_dependencies(mite_uf2 mite_pico mite_loader)

#
# The light gun test
#

# Measures the light gun's light sensor against an LED flashed in front of its lens: `device.py
# light_gun_test` boots it.
if (DEFINED MITE_LIGHT_GUN_TEST_LED_GPIO)
    add_executable(mite_light_gun_test light_gun_test.cpp)
    target_include_directories(mite_light_gun_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_compile_definitions(mite_light_gun_test PRIVATE ${board_definitions})
    target_link_libraries(mite_light_gun_test PRIVATE mite::warnings pico_stdlib)
    pico_set_binary_type(mite_light_gun_test no_flash)
    pico_enable_stdio_rtt(mite_light_gun_test 1)
    pico_enable_stdio_uart(mite_light_gun_test 0)
endif ()
