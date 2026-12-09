cmake_minimum_required(VERSION 3.20)

project(cmm366a LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Vendored dependencies (pinned). Fetched into build/_deps on first configure.
# We only populate them (download) and drive the build ourselves.
# ---------------------------------------------------------------------------
include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)   # allow single-arg FetchContent_Populate
endif()

FetchContent_Declare(cmsis_core
    GIT_REPOSITORY https://github.com/STMicroelectronics/cmsis_core.git
    GIT_TAG        v5.9.0        GIT_SHALLOW TRUE)
FetchContent_Declare(cmsis_device_f2
    GIT_REPOSITORY https://github.com/STMicroelectronics/cmsis-device-f2.git
    GIT_TAG        v2.2.6        GIT_SHALLOW TRUE)
FetchContent_Declare(tinyusb
    GIT_REPOSITORY https://github.com/hathach/tinyusb.git
    GIT_TAG        0.21.0        GIT_SHALLOW TRUE)

foreach(dep cmsis_core cmsis_device_f2 tinyusb)
    FetchContent_GetProperties(${dep})
    if(NOT ${dep}_POPULATED)
        FetchContent_Populate(${dep})
    endif()
endforeach()

file(GLOB_RECURSE _core_cm3 "${cmsis_core_SOURCE_DIR}/*core_cm3.h")
list(GET _core_cm3 0 _core_cm3_first)
get_filename_component(CMSIS_CORE_INC "${_core_cm3_first}" DIRECTORY)
set(CMSIS_DEV_INC "${cmsis_device_f2_SOURCE_DIR}/Include")
file(GLOB_RECURSE _startup "${cmsis_device_f2_SOURCE_DIR}/*startup_stm32f205xx.s")
set(STARTUP_S "")
foreach(_s ${_startup})
    if(_s MATCHES "/gcc/")
        set(STARTUP_S "${_s}")
    endif()
endforeach()
if(NOT STARTUP_S)
    message(FATAL_ERROR "startup_stm32f205xx.s (gcc) not found in ${cmsis_device_f2_SOURCE_DIR}")
endif()
set(SYSTEM_C "${cmsis_device_f2_SOURCE_DIR}/Source/Templates/system_stm32f2xx.c")

set(TUSB ${tinyusb_SOURCE_DIR}/src)
set(TUSB_SOURCES
    ${TUSB}/tusb.c
    ${TUSB}/common/tusb_fifo.c
    ${TUSB}/device/usbd.c
    ${TUSB}/class/cdc/cdc_device.c
    ${TUSB}/portable/synopsys/dwc2/dcd_dwc2.c
    ${TUSB}/portable/synopsys/dwc2/dwc2_common.c)

# Version: the release tag (YEAR.WEEK.N) when HEAD is one, else the short commit; "-dirty" marks
# uncommitted changes. As the gateway's (../CMakeLists.txt). The app's version then gains "-hang"
# with FW_TEST_HANG and "-debug" with FW_DEBUG, so no two different app builds share a version
# (the Manager's library and confirm_started go by it). The loader is the same in every build and
# keeps the plain version. Each must fit fw_id_t.version: 23 characters. Set when CMake
# configures: run the configure again after committing.
option(FW_TEST_HANG "Add the console command hang, to test the watchdog (test builds only)" OFF)
option(FW_DEBUG "Add the console commands modlog and module off (debug builds only)" OFF)
execute_process(
    COMMAND git describe --exact-match --dirty --match "[0-9]*.[0-9]*.[0-9]*"
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE FW_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT FW_VERSION)
    execute_process(
        COMMAND git describe --always --dirty --exclude "*"
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE FW_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
set(LOADER_VERSION "${FW_VERSION}")
if(FW_TEST_HANG)
    string(APPEND FW_VERSION "-hang")
endif()
if(FW_DEBUG)
    string(APPEND FW_VERSION "-debug")
endif()
foreach(_v LOADER_VERSION FW_VERSION)
    string(LENGTH "${${_v}}" _len)
    if(_len EQUAL 0 OR _len GREATER 23)
        message(FATAL_ERROR "Firmware version '${${_v}}' must be 1 to 23 characters")
    endif()
endforeach()
message(STATUS "Firmware version: ${FW_VERSION}, loader ${LOADER_VERSION}")

# ---------------------------------------------------------------------------
# bringup: a USB serial console for mapping the board (pins, UARTs, LEDs).
# ---------------------------------------------------------------------------
add_executable(bringup.elf
    bringup/main.c
    bringup/usb_descriptors.c
    ${TUSB_SOURCES}
    ${SYSTEM_C}
    ${STARTUP_S})
target_include_directories(bringup.elf PRIVATE
    bringup ${CMSIS_CORE_INC} ${CMSIS_DEV_INC} ${TUSB})
target_compile_definitions(bringup.elf PRIVATE STM32F205xx CFG_TUSB_MCU=OPT_MCU_STM32F2)
target_compile_options(bringup.elf PRIVATE -Os -g -Wall -Wextra -Wno-unused-parameter)
target_link_options(bringup.elf PRIVATE
    -T${CMAKE_SOURCE_DIR}/linker/stm32f205re.ld
    -Wl,-Map=${CMAKE_BINARY_DIR}/bringup.map)
add_custom_command(TARGET bringup.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary bringup.elf bringup.bin
    COMMAND ${CMAKE_SIZE} bringup.elf)

# ---------------------------------------------------------------------------
# cmm366a: the firmware (Modbus TCP gateway, settings page, console).
# src/app is plain C (tested on the host by tests/host.sh); src/hw is the board. LIB is the
# repository's src/lib: plain C shared with the gateway firmware, tested by its tests/host.sh.
# ---------------------------------------------------------------------------
set(LIB ${CMAKE_SOURCE_DIR}/../src/lib)
file(GLOB FW_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/app/*.c
    ${CMAKE_SOURCE_DIR}/src/hw/*.c)
list(APPEND FW_SOURCES ${LIB}/acl.c ${LIB}/ip4.c ${LIB}/modbus.c ${LIB}/sha256.c ${LIB}/pbkdf2.c ${LIB}/signreq.c)   # after src/hw, as before
# The settings page with Stopbit's shared parts put in (../web/shared, ../tools/embed.py), gzipped
# into a C array (build/gen/web_page.h).
file(GLOB WEB_SHARED CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/../web/shared/*")
add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/gen/web_page.h
    COMMAND python3 ${CMAKE_SOURCE_DIR}/../tools/embed.py ${CMAKE_SOURCE_DIR}/web/index.html
            ${CMAKE_BINARY_DIR}/gen/web_page.h
    DEPENDS ${CMAKE_SOURCE_DIR}/web/index.html ${WEB_SHARED} ${CMAKE_SOURCE_DIR}/../tools/embed.py
    COMMENT "Embedding web/index.html")
add_library(cmm366a_app OBJECT
    ${CMAKE_BINARY_DIR}/gen/web_page.h
    ${FW_SOURCES}
    ${TUSB_SOURCES}
    ${SYSTEM_C}
    ${STARTUP_S})
target_include_directories(cmm366a_app PRIVATE
    src/hw src/app ${LIB} ${CMAKE_BINARY_DIR}/gen ${CMSIS_CORE_INC} ${CMSIS_DEV_INC} ${TUSB})
target_compile_definitions(cmm366a_app PRIVATE STM32F205xx CFG_TUSB_MCU=OPT_MCU_STM32F2 FW_VERSION="${FW_VERSION}")
if(FW_TEST_HANG)                     # the options are declared with the version, above
    target_compile_definitions(cmm366a_app PRIVATE TEST_HANG)
endif()
if(FW_DEBUG)
    target_compile_definitions(cmm366a_app PRIVATE CMM_DEBUG)
endif()
target_compile_options(cmm366a_app PRIVATE -Os -g -Wall -Wextra)
# The app linked twice from the same objects, once per slot (linker/slot_a.ld, slot_b.ld).
foreach(s a b)
    add_executable(cmm366a-${s}.elf $<TARGET_OBJECTS:cmm366a_app>)
    target_link_options(cmm366a-${s}.elf PRIVATE
        -L${CMAKE_SOURCE_DIR}/linker -T${CMAKE_SOURCE_DIR}/linker/slot_${s}.ld
        -Wl,-Map=${CMAKE_BINARY_DIR}/cmm366a-${s}.map -Wl,--gc-sections)
    add_custom_command(TARGET cmm366a-${s}.elf POST_BUILD
        COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/check_ramfunc.py ${CMAKE_OBJDUMP} cmm366a-${s}.elf
        COMMAND ${CMAKE_OBJCOPY} -O binary cmm366a-${s}.elf cmm366a-${s}.bin
        COMMAND ${CMAKE_SIZE} cmm366a-${s}.elf)
endforeach()

# ---------------------------------------------------------------------------
# The loader: sector 0, at most 16 KB (linker/loader.ld). It picks the slot to start
# (src/app/slots.c) or hands over to the ROM's USB bootloader.
# docs/superpowers/specs/2026-12-07-cmm366a-loader-design.md
# ---------------------------------------------------------------------------
add_executable(cmm366a-loader.elf
    src/loader/main.c src/hw/clock.c src/app/slots.c ${LIB}/sha256.c ${SYSTEM_C} ${STARTUP_S})
target_include_directories(cmm366a-loader.elf PRIVATE
    src/hw src/app ${LIB} ${CMSIS_CORE_INC} ${CMSIS_DEV_INC})
target_compile_definitions(cmm366a-loader.elf PRIVATE STM32F205xx FW_VERSION="${LOADER_VERSION}")
target_compile_options(cmm366a-loader.elf PRIVATE -Os -g -Wall -Wextra)
target_link_options(cmm366a-loader.elf PRIVATE
    -L${CMAKE_SOURCE_DIR}/linker -T${CMAKE_SOURCE_DIR}/linker/loader.ld
    -Wl,-Map=${CMAKE_BINARY_DIR}/cmm366a-loader.map -Wl,--gc-sections)
add_custom_command(TARGET cmm366a-loader.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary cmm366a-loader.elf cmm366a-loader.bin
    COMMAND ${CMAKE_SIZE} cmm366a-loader.elf)

# The update file (both links) and the factory file (for USB DFU): tools/cmm_image.py, which
# checks every image's identity block and size first.
add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/cmm366a-update.bin ${CMAKE_BINARY_DIR}/cmm366a-factory.bin
    COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/cmm_image.py ${CMAKE_BINARY_DIR}/cmm366a-loader.bin
            ${CMAKE_BINARY_DIR}/cmm366a-a.bin ${CMAKE_BINARY_DIR}/cmm366a-b.bin ${CMAKE_BINARY_DIR}
    DEPENDS cmm366a-loader.elf cmm366a-a.elf cmm366a-b.elf ${CMAKE_SOURCE_DIR}/tools/cmm_image.py
    COMMENT "Making cmm366a-update.bin and cmm366a-factory.bin")
add_custom_target(cmm366a-images ALL
    DEPENDS ${CMAKE_BINARY_DIR}/cmm366a-update.bin ${CMAKE_BINARY_DIR}/cmm366a-factory.bin)
