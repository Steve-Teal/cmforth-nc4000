cmake_minimum_required(VERSION 3.18)

# Board: -DPICO_BOARD=pico (default), pico2, or adafruit_feather_rp2040_adalogger
include(pico_sdk_import.cmake)
project(novix C CXX ASM)
pico_sdk_init()

add_executable(novix novix.c)
target_link_libraries(novix pico_stdlib)
pico_enable_stdio_usb(novix 1)
pico_enable_stdio_uart(novix 0)
pico_add_extra_outputs(novix)

# Disk blocks on a microSD card: on by default for boards with a microSD
# slot, or ask for it with -DNOVIX_SD=ON (and give the pins, see blockdisk_sd.c).
if (PICO_BOARD STREQUAL "adafruit_feather_rp2040_adalogger")
    set(NOVIX_SD_DEFAULT ON)
else()
    set(NOVIX_SD_DEFAULT OFF)
endif()
option(NOVIX_SD "Serve cmFORTH disk blocks from BLOCKS.BLK on a microSD card" ${NOVIX_SD_DEFAULT})

if (NOVIX_SD)
    # Carl Kugler's FatFs + SD card driver for the RP2040/RP2350 (Apache-2.0).
    # Give -DSD_LIB_PATH=/path/to/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico to build
    # offline from a local copy; otherwise it is downloaded.
    if (SD_LIB_PATH)
        add_subdirectory(${SD_LIB_PATH}/src sdlib)
    else()
        include(FetchContent)
        FetchContent_Declare(sdlib
            GIT_REPOSITORY https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico.git
            GIT_TAG        v3.6.2
            SOURCE_SUBDIR  src)
        FetchContent_MakeAvailable(sdlib)
    endif()
    target_sources(novix PRIVATE blockdisk_sd.c)
    target_compile_definitions(novix PRIVATE NOVIX_SD=1)
    target_link_libraries(novix no-OS-FatFS-SD-SDIO-SPI-RPi-Pico)
else()
    target_compile_definitions(novix PRIVATE NOVIX_SD=0)
endif()
