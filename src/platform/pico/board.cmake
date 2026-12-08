# The board a firmware is for, from its file: MITE_BOARD names one in boards/, or gives the path of
# another (absolute, or from the source folder). A board file sets:
#
#   PICO_BOARD                    the Pico SDK's board, which gives the chip and the flash (one the
#                                 SDK lacks has its header in boards/sdk/, named after it)
#
# and, optionally, the video output a build gets unless it sets MITE_VIDEO_OUTPUT (a board with no
# obvious choice, as a Pico, sets none):
#
#   MITE_DEFAULT_VIDEO_OUTPUT     hdmi, composite or lcd
#
# and the GPIOs of the functions it has, all optional:
#
#   MITE_HDMI_LANE_GPIOS          HDMI: the TMDS data lanes (blue, also carrying the syncs; green;
#   MITE_HDMI_CLOCK_GPIO          red) and the clock, each a differential pair (P, then N on the
#                                 next GPIO; the clock's P even on the RP2040)
#   MITE_HDMI_SWAPPED_PAIRS       1 if each HDMI pair is wired the other way round, N then P
#   MITE_HDMI_DDC_GPIOS           HDMI DDC (SCL, SDA), if the board's port has it: idled, not used
#   MITE_HDMI_AUDIO_ONLY          1 if HDMI builds play sound over HDMI only: I2S and PWM audio may
#                                 then share GPIOs with HDMI, and only composite builds offer them
#   MITE_SD_CARD_SPI              the SD card in SPI mode, on that SPI instance: the clock, data out
#   MITE_SD_CARD_GPIOS            (CMD), data in (D0) and chip select (D3, driven by software), and
#   MITE_SD_CARD_UNUSED_GPIOS     the data lines left unused (D1 and D2), pulled up
#   MITE_PIO_USB_GPIO             PIO-USB: D+, then D- on the next GPIO (MITE_PIO_USB)
#   MITE_PIO_USB_POWER_GPIO       the switch of the PIO-USB port's 5 V, if it has one: driven high
#                                 by PIO-USB builds
#   MITE_NES_GAMEPAD1_GPIOS       each NES gamepad's clock, latch and data (the two may share the
#   MITE_NES_GAMEPAD2_GPIOS       clock and the latch), gamepad 2 only with gamepad 1
#   MITE_LIGHT_GUN_SENSOR_GPIO    the light gun's light sensor (D3 on port 2) and trigger (D4),
#   MITE_LIGHT_GUN_TRIGGER_GPIO   which may be NES gamepad 2's data
#   MITE_LIGHT_GUN_TEST_LED_GPIO  an LED in front of the light gun's lens, which stands in for a CRT
#                                 (mite_light_gun_test, MITE_LIGHT_GUN_LED)
#   MITE_COMPOSITE_GPIO_BASE      composite video: a GPIO per bit from this one up, least
#   MITE_COMPOSITE_RESISTORS      significant first, each through its resistor (5, in ohms) to the
#                                 RCA's center
#   MITE_LCD_SPI                  an LCD panel (an ILI9341 or an ST7789) on that SPI instance: the
#   MITE_LCD_GPIOS                clock, data out (SDI), data in (SDO), chip select, data/command
#                                 and reset (the last four on any GPIO; a module may lack data in,
#                                 and either chip select or reset)
#   MITE_I2S_DATA_GPIO            an I2S DAC: data, then the bit clock and, on the next GPIO, the
#   MITE_I2S_CLOCK_GPIO           word select
#   MITE_TLV320_GPIOS             if the I2S DAC is a TLV320DAC3100 codec, set up over I2C: SDA and
#                                 SCL (which may be HDMI's DDC lines), then its reset, held low
#                                 unless I2S plays
#   MITE_PWM_AUDIO_GPIOS          PWM audio: left (an even GPIO), then right (odd), ideally the next
#                                 GPIO, which drives both from one PWM slice rather than two, and
#                                 not I2S's data
#   MITE_PSRAM_CS_GPIO            the chip select of a PSRAM chip, which the board may lack: looked
#                                 for at startup (RP2350, on a GPIO with the XIP_CS1 function)
#
# and, optionally, the bytes at the flash's end that another program keeps, in whole sectors, which
# the ROM cache leaves alone:
#
#   MITE_FLASH_RESERVED_END
#
# Two functions may share a GPIO only if no build uses them at once: two video outputs, two audio
# outputs (one plays at a time), the test LED (composite only) and HDMI or the LCD, and HDMI with I2S
# or PWM audio if the board says HDMI_AUDIO_ONLY (board.cpp checks).
#
# `cmake -DMITE_BOARD=<board> -P board.cmake` prints the board's definitions as compiler flags, for
# the tools that build its code on a PC.

# Each variable, then how many values it takes (0 for any)
set(_mite_board_variables
    MITE_HDMI_LANE_GPIOS 3 MITE_HDMI_CLOCK_GPIO 1 MITE_HDMI_SWAPPED_PAIRS 1 MITE_HDMI_DDC_GPIOS 2
    MITE_HDMI_AUDIO_ONLY 1
    MITE_SD_CARD_SPI 1 MITE_SD_CARD_GPIOS 4 MITE_SD_CARD_UNUSED_GPIOS 0
    MITE_PIO_USB_GPIO 1 MITE_PIO_USB_POWER_GPIO 1
    MITE_NES_GAMEPAD1_GPIOS 3 MITE_NES_GAMEPAD2_GPIOS 3
    MITE_LIGHT_GUN_SENSOR_GPIO 1 MITE_LIGHT_GUN_TRIGGER_GPIO 1 MITE_LIGHT_GUN_TEST_LED_GPIO 1
    MITE_COMPOSITE_GPIO_BASE 1 MITE_COMPOSITE_RESISTORS 5
    MITE_LCD_SPI 1 MITE_LCD_GPIOS 6
    MITE_I2S_DATA_GPIO 1 MITE_I2S_CLOCK_GPIO 1 MITE_TLV320_GPIOS 3
    MITE_PWM_AUDIO_GPIOS 2
    MITE_PSRAM_CS_GPIO 1
    MITE_FLASH_RESERVED_END 1)
# The functions whose variables go together
set(_mite_board_groups
    MITE_HDMI_LANE_GPIOS,MITE_HDMI_CLOCK_GPIO
    MITE_SD_CARD_SPI,MITE_SD_CARD_GPIOS
    MITE_LIGHT_GUN_SENSOR_GPIO,MITE_LIGHT_GUN_TRIGGER_GPIO
    MITE_COMPOSITE_GPIO_BASE,MITE_COMPOSITE_RESISTORS
    MITE_LCD_SPI,MITE_LCD_GPIOS
    MITE_I2S_DATA_GPIO,MITE_I2S_CLOCK_GPIO)
get_filename_component(_mite_source_dir ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)

# Sets MITE_BOARD_FILE and what the board file sets, after checking it.
macro(mite_include_board)
    if (EXISTS ${_mite_source_dir}/src/platform/pico/boards/${MITE_BOARD}.cmake)
        set(MITE_BOARD_FILE ${_mite_source_dir}/src/platform/pico/boards/${MITE_BOARD}.cmake)
    else ()
        get_filename_component(MITE_BOARD_FILE "${MITE_BOARD}" ABSOLUTE BASE_DIR ${_mite_source_dir})
        if (NOT EXISTS ${MITE_BOARD_FILE})
            message(FATAL_ERROR "MITE_BOARD '${MITE_BOARD}' is neither a board in src/platform/pico/boards/ nor a file")
        endif ()
    endif ()
    get_filename_component(_mite_board_dir ${MITE_BOARD_FILE} DIRECTORY)
    set(PICO_BOARD_HEADER_DIRS ${_mite_board_dir}/sdk)
    get_cmake_property(_mite_before VARIABLES)
    include(${MITE_BOARD_FILE})
    get_cmake_property(_mite_after VARIABLES)
    list(REMOVE_ITEM _mite_after ${_mite_before})
    foreach (_mite_var IN LISTS _mite_after)
        if (_mite_var MATCHES "^MITE_" AND NOT _mite_var STREQUAL "MITE_DEFAULT_VIDEO_OUTPUT")
            list(FIND _mite_board_variables ${_mite_var} _mite_index)
            if (_mite_index EQUAL -1)
                message(FATAL_ERROR "${MITE_BOARD_FILE} sets ${_mite_var}, which isn't a board's (see src/platform/pico/board.cmake)")
            endif ()
        endif ()
    endforeach ()
    if (NOT DEFINED PICO_BOARD)
        message(FATAL_ERROR "${MITE_BOARD_FILE} doesn't set PICO_BOARD")
    endif ()
    set(_mite_vars ${_mite_board_variables})
    while (_mite_vars)
        list(POP_FRONT _mite_vars _mite_var _mite_count)
        list(LENGTH ${_mite_var} _mite_length)
        if (DEFINED ${_mite_var} AND NOT _mite_count EQUAL 0 AND NOT _mite_length EQUAL _mite_count)
            message(FATAL_ERROR "${MITE_BOARD_FILE}: ${_mite_var} takes ${_mite_count} values, not ${_mite_length}")
        endif ()
    endwhile ()
    foreach (_mite_group IN LISTS _mite_board_groups)
        string(REPLACE "," ";" _mite_group ${_mite_group})
        set(_mite_set "")
        foreach (_mite_var IN LISTS _mite_group)
            if (DEFINED ${_mite_var})
                list(APPEND _mite_set ${_mite_var})
            endif ()
        endforeach ()
        if (_mite_set AND NOT _mite_set STREQUAL _mite_group)
            list(JOIN _mite_group ", " _mite_group)
            message(FATAL_ERROR "${MITE_BOARD_FILE} sets some of ${_mite_group}, which go together")
        endif ()
    endforeach ()
    if (DEFINED MITE_PIO_USB_POWER_GPIO AND NOT DEFINED MITE_PIO_USB_GPIO)
        message(FATAL_ERROR "${MITE_BOARD_FILE} sets MITE_PIO_USB_POWER_GPIO without MITE_PIO_USB_GPIO")
    endif ()
    if (DEFINED MITE_TLV320_GPIOS AND NOT DEFINED MITE_I2S_DATA_GPIO)
        message(FATAL_ERROR "${MITE_BOARD_FILE} sets MITE_TLV320_GPIOS without MITE_I2S_DATA_GPIO")
    endif ()
    if (DEFINED MITE_NES_GAMEPAD2_GPIOS AND NOT DEFINED MITE_NES_GAMEPAD1_GPIOS)
        message(FATAL_ERROR "${MITE_BOARD_FILE} sets MITE_NES_GAMEPAD2_GPIOS without MITE_NES_GAMEPAD1_GPIOS")
    endif ()
endmacro ()

# The board's GPIOs as compile definitions (<variable>=<values>), for board.hpp
function(mite_board_definitions out)
    if (DEFINED MITE_SD_CARD_SPI AND NOT DEFINED MITE_SD_CARD_UNUSED_GPIOS)
        set(MITE_SD_CARD_UNUSED_GPIOS "")
    endif ()
    set(definitions "")
    set(vars ${_mite_board_variables})
    while (vars)
        list(POP_FRONT vars var count)
        if (DEFINED ${var})
            string(REPLACE ";" "," values "${${var}}")
            list(APPEND definitions "${var}=${values}")
        endif ()
    endwhile ()
    set(${out} ${definitions} PARENT_SCOPE)
endfunction ()

if (CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    mite_include_board()
    mite_board_definitions(definitions)
    list(TRANSFORM definitions PREPEND -D)
    list(JOIN definitions " " flags)
    execute_process(COMMAND ${CMAKE_COMMAND} -E echo "${flags}")
endif ()
