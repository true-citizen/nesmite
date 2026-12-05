# The PC programs

# The PC simulates a CRT picture, with settings of its own
target_compile_definitions(mite_features INTERFACE
    MITE_FEATURE_CRT_SIMULATION=1
    MITE_FEATURE_COMPOSITE_VIDEO=0
    MITE_FEATURE_LCD_VIDEO=0
    MITE_FEATURE_AUDIO_HDMI=0
    MITE_FEATURE_AUDIO_I2S=0
    MITE_FEATURE_AUDIO_PWM=0
    MITE_FEATURE_DIMMED_SCANLINES=1
    MITE_FEATURE_HDMI_720P=0
    MITE_FEATURE_PICO_BOOTLOADER=0
    MITE_FEATURE_BLUETOOTH=0)

# Shared by both programs. Objects, not a static library: the core calls back into it.
add_library(mite_pc OBJECT
    ../common/audio/time_stretch.cpp
    ../common/storage/data_files.cpp
    ../common/storage/fds.cpp
    ../common/storage/io.cpp
    ../common/storage/nes20_db.cpp
    ../common/storage/rom_folder.cpp
    input/input_script.cpp
    storage/io.cpp
    storage/nes20_db.cpp
    storage/rom_file.cpp
    video/frame_buffer.cpp
    log.cpp)

add_library(mite::pc ALIAS mite_pc)

# Home browses ../roms beside the current folder (../mite_run, where the programs run)
target_compile_definitions(mite_pc PUBLIC MITE_ROM_ROOT="../roms")

target_link_libraries(mite_pc
    PUBLIC
        mite::emu
        mite::ui
    PRIVATE
        mite::options
        mite::warnings)

add_subdirectory(headless)

# 3.4: SDL_SCALEMODE_PIXELART, and SDL_GPURenderState for the CRT's shaders
find_package(SDL3 3.4 CONFIG)
if (SDL3_FOUND)
    add_subdirectory(sdl)
else ()
    message(WARNING "SDL 3.4+ not found, so only mite_headless builds: install SDL's development files, "
        "or give the folder SDL was installed to with -DCMAKE_PREFIX_PATH=...")
endif ()
