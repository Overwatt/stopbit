cmake_minimum_required(VERSION 3.20)

project(stopbit LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Vendored dependencies (pinned). Fetched into build/_deps on first configure.
# We only POPULATE them (download); we drive the build ourselves rather than
# use the vendors' own CMakeLists.
# ---------------------------------------------------------------------------
include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)   # allow single-arg FetchContent_Populate
endif()

FetchContent_Declare(cmsis_core
    GIT_REPOSITORY https://github.com/STMicroelectronics/cmsis_core.git
    GIT_TAG        v5.9.0        GIT_SHALLOW TRUE)
FetchContent_Declare(cmsis_device_h7
    GIT_REPOSITORY https://github.com/STMicroelectronics/cmsis_device_h7.git
    GIT_TAG        v1.10.8       GIT_SHALLOW TRUE)
FetchContent_Declare(stm32h7xx_hal_driver
    GIT_REPOSITORY https://github.com/STMicroelectronics/stm32h7xx_hal_driver.git
    GIT_TAG        v1.11.7       GIT_SHALLOW TRUE)
FetchContent_Declare(lwip
    GIT_REPOSITORY https://github.com/lwip-tcpip/lwip.git
    GIT_TAG        STABLE-2_2_1_RELEASE GIT_SHALLOW TRUE)

# The release archive, not the repository: it has the generated sources. Supported to March 2029.
FetchContent_Declare(mbedtls
    URL      https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-4.1.2/mbedtls-4.1.2.tar.bz2
    URL_HASH SHA256=392215e5e4846df04e2f4c4516079303bd73edde837d8f3e68fb4d4d7ddf0126
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_DIR ${CMAKE_BINARY_DIR}/_deps/mbedtls4-src)

foreach(dep cmsis_core cmsis_device_h7 stm32h7xx_hal_driver lwip mbedtls)
    FetchContent_GetProperties(${dep})
    if(NOT ${dep}_POPULATED)
        FetchContent_Populate(${dep})
    endif()
endforeach()

# ---------------------------------------------------------------------------
# Locate headers/startup robustly (ST repo layouts vary between versions).
# ---------------------------------------------------------------------------
file(GLOB_RECURSE _core_cm7 "${cmsis_core_SOURCE_DIR}/*core_cm7.h")
list(GET _core_cm7 0 _core_cm7_first)
get_filename_component(CMSIS_CORE_INC "${_core_cm7_first}" DIRECTORY)

set(CMSIS_DEV_INC "${cmsis_device_h7_SOURCE_DIR}/Include")
# Pick the GCC startup variant (there are also arm/ and iar/ assembler syntaxes).
file(GLOB_RECURSE _startup "${cmsis_device_h7_SOURCE_DIR}/*startup_stm32h750xx.s")
set(STARTUP_S "")
foreach(_s ${_startup})
    if(_s MATCHES "/gcc/")
        set(STARTUP_S "${_s}")
    endif()
endforeach()
if(NOT STARTUP_S)
    message(FATAL_ERROR "GCC startup_stm32h750xx.s not found")
endif()
file(GLOB_RECURSE _sysfile "${cmsis_device_h7_SOURCE_DIR}/*system_stm32h7xx.c")
list(GET _sysfile 0 SYSTEM_C)

set(HAL_INC "${stm32h7xx_hal_driver_SOURCE_DIR}/Inc")
file(GLOB HAL_SRC "${stm32h7xx_hal_driver_SOURCE_DIR}/Src/*.c")
list(FILTER HAL_SRC EXCLUDE REGEX ".*_template\\.c$")

message(STATUS "CMSIS core inc : ${CMSIS_CORE_INC}")
message(STATUS "Startup        : ${STARTUP_S}")
message(STATUS "System file    : ${SYSTEM_C}")

# ---------------------------------------------------------------------------
# lwIP (raw API only).
# ---------------------------------------------------------------------------
file(GLOB LWIP_SRC
    "${lwip_SOURCE_DIR}/src/core/*.c"
    "${lwip_SOURCE_DIR}/src/core/ipv4/*.c"
    "${lwip_SOURCE_DIR}/src/apps/mdns/*.c")
list(APPEND LWIP_SRC "${lwip_SOURCE_DIR}/src/netif/ethernet.c")
set(LWIP_MQTT_SRC "${lwip_SOURCE_DIR}/src/apps/mqtt/mqtt.c" "${lwip_SOURCE_DIR}/src/apps/sntp/sntp.c")

# ---------------------------------------------------------------------------
# mbedTLS (app only). The calls a handshake spends its time in are renamed where they
# are made, to ones in tls.c that let the main loop in first; see worker.h.
# ---------------------------------------------------------------------------
set(PSA_DIR "${mbedtls_SOURCE_DIR}/tf-psa-crypto")
file(GLOB MBEDTLS_SRC "${mbedtls_SOURCE_DIR}/library/*.c" "${PSA_DIR}/core/*.c" "${PSA_DIR}/drivers/builtin/src/*.c"
    "${PSA_DIR}/extras/*.c" "${PSA_DIR}/platform/*.c" "${PSA_DIR}/utilities/*.c")
# Its private headers, which our own sources do not see.
set(MBEDTLS_PRIVATE "${mbedtls_SOURCE_DIR}/library" "${PSA_DIR}/core" "${PSA_DIR}/dispatch" "${PSA_DIR}/drivers/builtin/src"
    "${PSA_DIR}/extras" "${PSA_DIR}/platform" "${PSA_DIR}/utilities")
set(MBEDTLS_PUBLIC "${mbedtls_SOURCE_DIR}/include" "${PSA_DIR}/include" "${PSA_DIR}/drivers/builtin/include")
set_source_files_properties(${MBEDTLS_SRC} PROPERTIES COMPILE_OPTIONS "-w" INCLUDE_DIRECTORIES "${MBEDTLS_PRIVATE}")
set(BN "${PSA_DIR}/drivers/builtin/src")
set_source_files_properties("${BN}/ecp.c" PROPERTIES
    COMPILE_OPTIONS "-w;-O2" COMPILE_DEFINITIONS mbedtls_mpi_mul_mpi=tls_mpi_mul_mpi)
set_source_files_properties("${BN}/bignum_core.c" PROPERTIES
    COMPILE_OPTIONS "-w;-O2" COMPILE_DEFINITIONS memcpy=tls_core_memcpy)
set_source_files_properties("${BN}/psa_crypto_hash.c" "${PSA_DIR}/extras/md.c" PROPERTIES
    COMPILE_DEFINITIONS mbedtls_sha256_update=tls_sha256_update)
# AES-GCM for records goes to gcm_hw.c.
set_source_files_properties("${BN}/psa_crypto_aead.c" PROPERTIES COMPILE_DEFINITIONS
    "mbedtls_gcm_setkey=tls_gcm_setkey;mbedtls_gcm_crypt_and_tag=tls_gcm_crypt_and_tag;mbedtls_gcm_auth_decrypt=tls_gcm_auth_decrypt;mbedtls_gcm_free=tls_gcm_free")
set_source_files_properties("${BN}/bignum.c" "${BN}/ecp_curves.c" "${BN}/aes.c" "${BN}/gcm.c" "${BN}/sha256.c" PROPERTIES COMPILE_OPTIONS "-w;-O2")

# ---------------------------------------------------------------------------
# Update key: generated once into secrets/ (gitignored), compiled into images.
# ---------------------------------------------------------------------------
find_package(Python3 REQUIRED COMPONENTS Interpreter)
# -DUPDATE_KEY=none builds with no update key at all, for images that are published: a key
# inside a public file can be read out of it. Such images accept only the web password's key.
set(UPDATE_KEY "" CACHE STRING "none: build without an update key (public images)")
if(UPDATE_KEY STREQUAL "none")
    add_compile_definitions(NO_UPDATE_KEY)
    file(REMOVE ${CMAKE_BINARY_DIR}/gen/secret_key.h)
    message(STATUS "Update key: none")
elseif(UPDATE_KEY STREQUAL "")
    execute_process(
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/gen_key.py
                ${CMAKE_SOURCE_DIR}/secrets/n540.key ${CMAKE_BINARY_DIR}/gen/secret_key.h
        COMMAND_ERROR_IS_FATAL ANY)
else()
    message(FATAL_ERROR "UPDATE_KEY must be empty or 'none'")
endif()

# Version: the release tag (YEAR.WEEK.N, annotated) when HEAD is one, else the short commit;
# "-dirty" marks uncommitted changes. It must fit fw_id_t.version: 23 characters.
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
string(LENGTH "${FW_VERSION}" FW_VERSION_LEN)
if(FW_VERSION_LEN EQUAL 0 OR FW_VERSION_LEN GREATER 23)
    message(FATAL_ERROR "Firmware version '${FW_VERSION}' must be 1 to 23 characters")
endif()
message(STATUS "Firmware version: ${FW_VERSION}")

# ---------------------------------------------------------------------------
# n540_image(<name> <linker script> <sources...>) -> <name>.elf / <name>.bin
# ---------------------------------------------------------------------------
# Board: n540 (the default) or n580. Build each in its own directory (build/, build-n580/).
set(BOARD n540 CACHE STRING "Board: n540 or n580")
set_property(CACHE BOARD PROPERTY STRINGS n540 n580)
if(NOT BOARD MATCHES "^(n540|n580)$")
    message(FATAL_ERROR "BOARD must be n540 or n580, not '${BOARD}'")
endif()
message(STATUS "Board: ${BOARD}")

function(n540_image name ldscript)
    add_executable(${name}.elf ${ARGN} ${HAL_SRC} ${SYSTEM_C} ${STARTUP_S})
    target_include_directories(${name}.elf PRIVATE
        ${CMAKE_SOURCE_DIR}/src/board/${BOARD}
        ${CMAKE_SOURCE_DIR}/src/core
        ${CMAKE_SOURCE_DIR}/src/common
        ${CMAKE_SOURCE_DIR}/src/lib
        ${CMAKE_SOURCE_DIR}/src/app
        ${CMAKE_SOURCE_DIR}/src/http
        ${CMAKE_SOURCE_DIR}/src/net
        ${CMAKE_BINARY_DIR}/gen)
    target_include_directories(${name}.elf SYSTEM PRIVATE
        ${lwip_SOURCE_DIR}/src/include
        ${CMSIS_CORE_INC} ${CMSIS_DEV_INC} ${HAL_INC} ${HAL_INC}/Legacy)
    target_compile_definitions(${name}.elf PRIVATE
        STM32H750xx USE_HAL_DRIVER FW_VERSION="${FW_VERSION}")
    if(BOARD STREQUAL "n580")
        target_compile_definitions(${name}.elf PRIVATE BOARD_N580)
    endif()
    target_compile_options(${name}.elf PRIVATE -Wall -Wextra -Os -g3)
    target_link_options(${name}.elf PRIVATE
        -L${CMAKE_SOURCE_DIR}/linker -T${ldscript}
        -Wl,-Map=${name}.map,--cref -Wl,--print-memory-usage
        -Wl,--no-warn-rwx-segments)
    set_target_properties(${name}.elf PROPERTIES LINK_DEPENDS
        "${CMAKE_SOURCE_DIR}/linker/${ldscript};${CMAKE_SOURCE_DIR}/linker/sections.ld")
    add_custom_command(TARGET ${name}.elf POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary -R .dma_d2 -R .d2_bss -R .itcm_bss -R .d3_bss $<TARGET_FILE:${name}.elf> ${name}.bin
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${name}.elf>)
endfunction()

file(GLOB CORE_SRC   "${CMAKE_SOURCE_DIR}/src/core/stm32h7xx_it.c" "${CMAKE_SOURCE_DIR}/src/core/system_clock.c")
file(GLOB COMMON_SRC "${CMAKE_SOURCE_DIR}/src/common/*.c")
# src/lib: plain C shared with the CMM366A firmware (cmm366a/). sha256.c joins COMMON_SRC where
# src/common/sha256.c used to be, so the loader links in the same order and its bytes don't move.
list(FIND COMMON_SRC "${CMAKE_SOURCE_DIR}/src/common/slots.c" _slots)
if(_slots EQUAL -1)
    message(FATAL_ERROR "src/common/slots.c not found: place src/lib/sha256.c in COMMON_SRC by hand")
endif()
list(INSERT COMMON_SRC ${_slots} "${CMAKE_SOURCE_DIR}/src/lib/sha256.c")
# The gateway's share of src/lib, named one by one: src/lib also holds code only the CMM366A uses
# (signreq.c, pbkdf2.c), and this build keeps unused functions. sha256.c is in COMMON_SRC.
set(LIB_SRC ${CMAKE_SOURCE_DIR}/src/lib/acl.c ${CMAKE_SOURCE_DIR}/src/lib/ip4.c
            ${CMAKE_SOURCE_DIR}/src/lib/modbus.c)
file(GLOB NET_SRC    "${CMAKE_SOURCE_DIR}/src/net/*.c")
file(GLOB HTTP_SRC   "${CMAKE_SOURCE_DIR}/src/http/*.c")
file(GLOB LOADER_SRC "${CMAKE_SOURCE_DIR}/src/loader/*.c")
file(GLOB APP_SRC    "${CMAKE_SOURCE_DIR}/src/app/*.c")
file(GLOB IPALIAS_SRC "${CMAKE_SOURCE_DIR}/src/ipalias/*.c")   # the application's only: src/net goes into the loader too

# The same loader, linked for internal flash and for SRAM (SWD testing).
foreach(where flash ram)
    n540_image(loader_${where} loader_${where}.ld
        ${LOADER_SRC} ${CORE_SRC} ${COMMON_SRC} ${NET_SRC} ${HTTP_SRC} ${LWIP_SRC})
endforeach()

# The N580 install program: the loader's code with INSTALLER, run from RAM by the stub.
if(BOARD STREQUAL "n580")
    n540_image(installer_ram loader_ram.ld
        ${LOADER_SRC} ${CORE_SRC} ${COMMON_SRC} ${NET_SRC} ${HTTP_SRC} ${LWIP_SRC}
        ${CMAKE_SOURCE_DIR}/src/installer/install.c ${CMAKE_SOURCE_DIR}/src/installer/plan.c)
    target_compile_definitions(installer_ram.elf PRIVATE INSTALLER)
    target_include_directories(installer_ram.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/installer)

    # The restore programs: write saved images (stock) back (tools/restorerun.py). restore_ram
    # runs from RAM over SWD; restore_net is sent to a running loader (POST /run) and takes the
    # pieces over the network. Neither is ever released.
    set(RESTORE_SRC ${CMAKE_SOURCE_DIR}/src/installer/restore_cmd.c ${CMAKE_SOURCE_DIR}/src/installer/restore_hw.c)
    n540_image(restore_ram loader_ram.ld
        ${LOADER_SRC} ${CORE_SRC} ${COMMON_SRC} ${NET_SRC} ${HTTP_SRC} ${LWIP_SRC}
        ${CMAKE_SOURCE_DIR}/src/installer/restore.c ${RESTORE_SRC})
    target_compile_definitions(restore_ram.elf PRIVATE RESTORE)
    target_include_directories(restore_ram.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/installer)
    n540_image(restore_net restore_net.ld
        ${LOADER_SRC} ${CORE_SRC} ${COMMON_SRC} ${NET_SRC} ${HTTP_SRC} ${LWIP_SRC} ${RESTORE_SRC})
    target_compile_definitions(restore_net.elf PRIVATE RESTORE_NET)
    target_include_directories(restore_net.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/installer)

    # The stub the stock boot code starts in place from QSPI: no HAL, no startup file, no libraries.
    add_executable(installer_stub.elf ${CMAKE_SOURCE_DIR}/src/installer/stub.c)
    target_include_directories(installer_stub.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/installer ${CMAKE_SOURCE_DIR}/src/common)
    target_include_directories(installer_stub.elf SYSTEM PRIVATE ${CMSIS_CORE_INC} ${CMSIS_DEV_INC})
    target_compile_definitions(installer_stub.elf PRIVATE STM32H750xx)
    target_compile_options(installer_stub.elf PRIVATE -Wall -Wextra -Os -g3 -ffreestanding -fno-builtin
        -fno-tree-loop-distribute-patterns -fno-pic -mno-unaligned-access)
    target_link_options(installer_stub.elf PRIVATE -nostartfiles -nostdlib -T${CMAKE_SOURCE_DIR}/linker/installer_xip.ld
        -Wl,-Map=installer_stub.map -Wl,--print-memory-usage -Wl,--no-warn-rwx-segments)
    set_target_properties(installer_stub.elf PROPERTIES LINK_DEPENDS ${CMAKE_SOURCE_DIR}/linker/installer_xip.ld)
    add_custom_command(TARGET installer_stub.elf POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:installer_stub.elf> installer_stub.bin)

    # The whole installer file, as the stock web page takes it: the stub, then the three programs.
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/stopbit-n580-install.bin
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/mkinstaller.py
                installer_stub.bin installer_ram.bin app.bin loader_flash.bin stopbit-n580-install.bin
        DEPENDS installer_stub.elf installer_ram.elf app.elf loader_flash.elf
                ${CMAKE_SOURCE_DIR}/tools/mkinstaller.py ${CMAKE_SOURCE_DIR}/tools/mkstock.py
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    add_custom_target(installer ALL DEPENDS ${CMAKE_BINARY_DIR}/stopbit-n580-install.bin)

    # With -DUSR_UPLOAD_KEY_FILE=path (32 hex characters, never in the repository), also the file the
    # stock page accepts: the installer encrypted as the stock firmware expects (tools/usrcrypt.py).
    set(USR_UPLOAD_KEY_FILE "" CACHE FILEPATH "Key file for the stock web page's upload encryption (N580)")
    if(USR_UPLOAD_KEY_FILE)
        add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/stopbit-n580-install-usr.bin
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/usrcrypt.py
                    ${USR_UPLOAD_KEY_FILE} stopbit-n580-install.bin stopbit-n580-install-usr.bin
            DEPENDS ${CMAKE_BINARY_DIR}/stopbit-n580-install.bin ${CMAKE_SOURCE_DIR}/tools/usrcrypt.py ${USR_UPLOAD_KEY_FILE}
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
        add_custom_target(installer_usr ALL DEPENDS ${CMAKE_BINARY_DIR}/stopbit-n580-install-usr.bin)
        add_dependencies(installer_usr installer)
    endif()
endif()

# The page with web/shared's parts put in (tools/embed.py), gzipped into a C array.
file(GLOB WEB_SHARED CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/web/shared/*")
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/gen/web_page.h
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/embed.py
            ${CMAKE_SOURCE_DIR}/web/index.html ${CMAKE_BINARY_DIR}/gen/web_page.h
    DEPENDS ${CMAKE_SOURCE_DIR}/web/index.html ${WEB_SHARED} ${CMAKE_SOURCE_DIR}/tools/embed.py)
file(GLOB PROFILE_TXT CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/profiles/*.txt")
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/gen/profiles_gen.h
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/embed_profiles.py
            ${CMAKE_BINARY_DIR}/gen/profiles_gen.h ${PROFILE_TXT}
    DEPENDS ${PROFILE_TXT} ${CMAKE_SOURCE_DIR}/tools/embed_profiles.py)
n540_image(app app_ram.ld ${LWIP_MQTT_SRC}
    ${CMAKE_BINARY_DIR}/gen/web_page.h ${CMAKE_BINARY_DIR}/gen/profiles_gen.h
    ${APP_SRC} ${LIB_SRC} ${IPALIAS_SRC} ${CORE_SRC} ${COMMON_SRC} ${NET_SRC} ${HTTP_SRC} ${LWIP_SRC} ${MBEDTLS_SRC})
target_include_directories(app.elf SYSTEM PRIVATE ${MBEDTLS_PUBLIC})
target_include_directories(app.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/ipalias)
target_compile_definitions(app.elf PRIVATE MBEDTLS_CONFIG_FILE="mbedtls_cfg.h" TF_PSA_CRYPTO_CONFIG_FILE="crypto_cfg.h")
# -DAPP_LTO=ON: the application optimised as a whole at link time, which makes it about
# 15 KB smaller (measured 2026-11-27: 314 KB for 330 KB). Off unless asked for: nothing
# needs the room yet, and an image built this way has not been run on a gateway. Never the
# loader, which is to stay byte for byte what is installed.
option(APP_LTO "Link-time optimisation for the application" OFF)
if(APP_LTO)
    target_compile_options(app.elf PRIVATE -flto)
    target_link_options(app.elf PRIVATE -flto -Os)
endif()
# -DAPP_TEST=TEST_HANG or TEST_NONET builds deliberately broken apps.
set(APP_TEST "" CACHE STRING "broken-app variant for rollback tests")
target_compile_definitions(app.elf PRIVATE APP_IMAGE ${APP_TEST})
