# A firmware build's name, which the scripts, the build folders and the release files go by, sets the
# board and the build's options (MITE_BUILD, before project()). Its words come in this order:
#
#   <board>[_riscv]_(hdmi|composite|lcd)[_piousb]
#
# e.g. pico2_composite, pico2_riscv_hdmi. The board is a file in boards/, riscv builds for an
# RP2350's RISC-V cores, and piousb reads the USB gamepads on the PIO-USB port.

# Takes the last word off the name if it's one of these, into var
macro(_mite_take_word words var)
    if (_mite_rest MATCHES "^(.+)_(${words})$")
        set(_mite_rest ${CMAKE_MATCH_1})
        set(${var} ${CMAKE_MATCH_2})
    else ()
        set(${var} "")
    endif ()
endmacro ()

set(_mite_rest ${MITE_BUILD})
_mite_take_word(piousb _mite_piousb)
_mite_take_word("hdmi|composite|lcd" _mite_video)
_mite_take_word(riscv _mite_riscv)
set(_mite_grammar "<board>[_riscv]_(hdmi|composite|lcd)[_piousb]")
if (NOT _mite_video OR NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/boards/${_mite_rest}.cmake)
    message(FATAL_ERROR "MITE_BUILD '${MITE_BUILD}' isn't ${_mite_grammar}, with a board in src/platform/pico/boards/")
endif ()
set(MITE_BOARD ${_mite_rest} CACHE STRING "" FORCE)
set(MITE_VIDEO_OUTPUT ${_mite_video} CACHE STRING "" FORCE)
if (_mite_piousb)
    set(MITE_PIO_USB ON CACHE BOOL "" FORCE)
else ()
    set(MITE_PIO_USB OFF CACHE BOOL "" FORCE)
endif ()
if (_mite_riscv)
    set(PICO_PLATFORM rp2350-riscv CACHE STRING "" FORCE)
endif ()
