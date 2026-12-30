cmake_minimum_required(VERSION 3.16)

option(XORBIT_BUILD_HOST_TESTS "Build native host unit tests (no Pico SDK required)" OFF)
option(XORBIT_ENABLE_SANITIZERS "Enable ASan + UBSan for host unit tests" ON)
set(XORBIT_FIRMWARE_VERSION "0.3.0" CACHE STRING "Firmware version shown on boot splash and in binary metadata")
option(XORBIT_BETA_BUILD "Mark firmware as beta on device screens and binary metadata" ON)

if(XORBIT_BETA_BUILD)
    set(XORBIT_DISPLAY_VERSION "${XORBIT_FIRMWARE_VERSION}-beta")
    set(XORBIT_BETA_BUILD_INT 1)
else()
    set(XORBIT_DISPLAY_VERSION "${XORBIT_FIRMWARE_VERSION}")
    set(XORBIT_BETA_BUILD_INT 0)
endif()

set(XORBIT_WARNING_FLAGS
    -Wall
    -Wextra
    -Werror
    -Wconversion
    -Wshadow
    -fstack-protector-strong
)

set(XORBIT_ENTROPY_SOURCES
    src/entropy/zeroize.c
    src/entropy/sha256_sw.c
    src/entropy/sha256_verify.c
    src/entropy/dice.c
    src/entropy/trng_mix.c
    src/entropy/bip39.c
    src/entropy/combine.c
)

# ==============================================================================
# 1. Native Host Unit Test Target (host-test)
# ==============================================================================
if(XORBIT_BUILD_HOST_TESTS)
    project(xorbit_pi_host C)
    set(CMAKE_C_STANDARD 11)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)

    enable_testing()

    add_library(xorbit_host_core STATIC
        ${XORBIT_ENTROPY_SOURCES}
        src/drivers/rng90_proto.c
    )
    target_include_directories(xorbit_host_core PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_compile_options(xorbit_host_core PRIVATE ${XORBIT_WARNING_FLAGS})

    if(XORBIT_ENABLE_SANITIZERS)
        target_compile_options(xorbit_host_core PUBLIC
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
            -g
        )
        target_link_options(xorbit_host_core PUBLIC
            -fsanitize=address,undefined
        )
    endif()

    set(XORBIT_HOST_TESTS
        test_sha256
        test_dice
        test_dice_compat
        test_bip39
        test_rng90_proto
        test_combine
    )

    foreach(t IN LISTS XORBIT_HOST_TESTS)
        add_executable(${t} tests/host/${t}.c)
        target_link_libraries(${t} PRIVATE xorbit_host_core)
        target_compile_options(${t} PRIVATE ${XORBIT_WARNING_FLAGS})
        add_test(NAME ${t} COMMAND ${t})
    endforeach()

    # Viewport-adaptive UX presenter test (mocks drivers/display.h across sizes)
    add_executable(test_ux_view
        tests/host/test_ux_view.c
        src/ux/gfx.c
        src/ux/ux_view.c
    )
    target_link_libraries(test_ux_view PRIVATE xorbit_host_core)
    target_compile_definitions(test_ux_view PRIVATE
        XORBIT_FIRMWARE_VERSION="${XORBIT_DISPLAY_VERSION}"
        XORBIT_BETA_BUILD=${XORBIT_BETA_BUILD_INT}
    )
    target_compile_options(test_ux_view PRIVATE ${XORBIT_WARNING_FLAGS})
    add_test(NAME test_ux_view COMMAND test_ux_view)

    return()
endif()

# ==============================================================================
# 2. RP2350 Firmware Targets (Pico-LCD-1.14 & Pico-LCD-1.3)
# ==============================================================================
set(PICO_BOARD pico2 CACHE STRING "Raspberry Pi Pico 2 (RP2350)")
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "RP2350 Arm Cortex-M33 Secure")

if(NOT DEFINED PICO_SDK_PATH AND DEFINED ENV{PICO_SDK_PATH})
    set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
endif()

if(NOT DEFINED PICO_SDK_PATH OR NOT EXISTS "${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
    message(FATAL_ERROR
        "PICO_SDK_PATH is not set or invalid. Set PICO_SDK_PATH to build RP2350 firmware, "
        "or pass -DXORBIT_BUILD_HOST_TESTS=ON to build host unit tests."
    )
endif()

include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")

project(xorbit_pi_firmware C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)

# Deterministic build path remapping across both firmware and SDK objects
add_compile_options(
    "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=/src"
    "-ffile-prefix-map=${CMAKE_BINARY_DIR}=/build"
    "-ffile-prefix-map=${PICO_SDK_PATH}=/pico-sdk"
    "-fdebug-prefix-map=${CMAKE_SOURCE_DIR}=/src"
    "-fdebug-prefix-map=${CMAKE_BINARY_DIR}=/build"
    "-fdebug-prefix-map=${PICO_SDK_PATH}=/pico-sdk"
)

# scripts/verify_rng.py checks the effective compile definitions per object.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

pico_sdk_init()

# 3 KB Core 0 stack in 4 KB SCRATCH_Y (0x20081400..0x20082000), leaving 1 KB
# below __StackBottom for the 32-byte MPU stack guard and HardFault frame.
add_compile_definitions(PICO_STACK_SIZE=0xC00)

# Disable Pico SDK shared-IRQ handler chains so hardware_irq never emits
# self-modifying Thumb trampolines (irq_handler_chain_slots) in SRAM .data,
# which would fault under strict Cortex-M33 MPU SRAM W^X (XN=1) when
# pico_stdio_usb handles USBCTRL_IRQ. With shared handlers disabled,
# dcd_rp2040_irq registers exclusively in XIP Flash and pico_stdio_usb uses
# its built-in 1 ms timer_task alarm.
add_compile_definitions(PICO_DISABLE_SHARED_IRQ_HANDLERS=1)

# Pure C auditable entropy core (host-buildable with zero SDK dependencies;
# on RP2350 builds, links header-only hardware_rcp for CP7 fault-injection
# hardening via src/entropy/xorbit_rcp.h).
add_library(xorbit_entropy STATIC
    ${XORBIT_ENTROPY_SOURCES}
    src/drivers/rng90_proto.c
)
target_include_directories(xorbit_entropy PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(xorbit_entropy PRIVATE ${XORBIT_WARNING_FLAGS})
target_link_libraries(xorbit_entropy PRIVATE
    pico_base_headers
    pico_platform_headers
    hardware_rcp
)

# Shared board-agnostic firmware C sources (zero XORBIT_BOARD_* macros)
set(XORBIT_SHARED_C_SOURCES
    src/drivers/rng90_i2c.c
    src/drivers/rp2350_trng.c
    src/drivers/rp2350_sha256.c
    src/ux/gfx.c
    src/ux/ux_view.c
    src/ux/ux.c
    src/security/harden.c
)

set(XORBIT_SHARED_SOURCES
    ${XORBIT_SHARED_C_SOURCES}
    src/security/panic_wipe.S
)

# Board-specific display + input drivers (compiled per board profile)
set(XORBIT_BOARD_DRIVER_SOURCES
    src/drivers/st7789.c
    src/drivers/input.c
)

# Apply strict warning flags strictly to xorbit-pi sources (not Pico SDK / TinyUSB)
set(XORBIT_ALL_OWN_SOURCES
    ${XORBIT_SHARED_C_SOURCES}
    ${XORBIT_BOARD_DRIVER_SOURCES}
    src/apps/main_release.c
    src/apps/main_bench.c
)
set_source_files_properties(${XORBIT_ALL_OWN_SOURCES} PROPERTIES
    COMPILE_OPTIONS "${XORBIT_WARNING_FLAGS}"
)
set_source_files_properties(src/security/panic_wipe.S PROPERTIES
    COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
)

set(XORBIT_PICO_LIBS
    pico_stdlib
    hardware_spi
    hardware_pwm
    hardware_i2c
    hardware_gpio
    hardware_resets
    hardware_sync
)

set(XORBIT_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/linker/xorbit_memmap.ld")

# Helper to register both release (USB held in reset, zero stdio) and bench
# (USB CDC streaming CLI) firmware targets for a given board/display profile.
function(xorbit_add_board_targets BOARD_SUFFIX BOARD_DEFINE)
    set(BOARD_OBJ "xorbit_board_${BOARD_SUFFIX}")
    set(REL_TGT   "xorbit_release_${BOARD_SUFFIX}")
    set(BENCH_TGT "xorbit_bench_${BOARD_SUFFIX}")

    # Compile display & input drivers once per board with ONLY the board macro
    add_library(${BOARD_OBJ} OBJECT ${XORBIT_BOARD_DRIVER_SOURCES})
    target_include_directories(${BOARD_OBJ} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(${BOARD_OBJ} PRIVATE ${BOARD_DEFINE})
    target_link_libraries(${BOARD_OBJ} PRIVATE
        hardware_spi_headers
        hardware_pwm_headers
        hardware_gpio_headers
        hardware_resets_headers
        pico_time_headers
        pico_stdlib_headers
    )

    # Release target (Production — USB held in reset, zero stdio)
    add_executable(${REL_TGT}
        ${XORBIT_SHARED_SOURCES}
        $<TARGET_OBJECTS:${BOARD_OBJ}>
        src/apps/main_release.c
    )
    target_include_directories(${REL_TGT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(${REL_TGT} PRIVATE
        XORBIT_FIRMWARE_VERSION="${XORBIT_DISPLAY_VERSION}"
        XORBIT_BETA_BUILD=${XORBIT_BETA_BUILD_INT}
        XORBIT_RELEASE_BUILD=1
    )
    target_link_libraries(${REL_TGT} PRIVATE xorbit_entropy ${XORBIT_PICO_LIBS})
    pico_set_linker_script(${REL_TGT} "${XORBIT_LINKER_SCRIPT}")
    target_link_options(${REL_TGT} PRIVATE
        "-Wl,--build-id=none"
        "-Wl,--wrap=panic"
    )
    pico_set_program_name(${REL_TGT} "xorbit-pi-release-${BOARD_SUFFIX}")
    pico_set_program_version(${REL_TGT} "${XORBIT_DISPLAY_VERSION}")
    pico_enable_stdio_usb(${REL_TGT} 0)
    pico_enable_stdio_uart(${REL_TGT} 0)
    pico_add_extra_outputs(${REL_TGT})

    # Bench target (Unlocked Dev Board — USB CDC entropy streaming CLI)
    add_executable(${BENCH_TGT}
        ${XORBIT_SHARED_SOURCES}
        $<TARGET_OBJECTS:${BOARD_OBJ}>
        src/apps/main_bench.c
    )
    target_include_directories(${BENCH_TGT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(${BENCH_TGT} PRIVATE
        XORBIT_FIRMWARE_VERSION="${XORBIT_DISPLAY_VERSION}"
        XORBIT_BETA_BUILD=${XORBIT_BETA_BUILD_INT}
        # Raw binary entropy streams (trng-raw, trng-restart, rng90-raw, combined)
        # go over stdout; disable pico_stdio CR/LF translation so 0x0A bytes are
        # never expanded to 0x0D 0x0A.
        PICO_STDIO_ENABLE_CRLF_SUPPORT=0
    )
    target_link_libraries(${BENCH_TGT} PRIVATE
        xorbit_entropy
        ${XORBIT_PICO_LIBS}
        hardware_watchdog
    )
    pico_set_linker_script(${BENCH_TGT} "${XORBIT_LINKER_SCRIPT}")
    target_link_options(${BENCH_TGT} PRIVATE
        "-Wl,--build-id=none"
        "-Wl,--wrap=panic"
    )
    pico_set_program_name(${BENCH_TGT} "xorbit-pi-bench-${BOARD_SUFFIX}")
    pico_set_program_version(${BENCH_TGT} "${XORBIT_DISPLAY_VERSION}")
    pico_enable_stdio_usb(${BENCH_TGT} 1)
    pico_enable_stdio_uart(${BENCH_TGT} 0)
    pico_add_extra_outputs(${BENCH_TGT})
endfunction()

# Waveshare Pico-LCD-1.14 (240x135, 5-way joystick + A/B)
xorbit_add_board_targets(lcd114 XORBIT_BOARD_PICO_LCD_114)

# Waveshare Pico-LCD-1.3 (240x240, 5-way joystick + A/B; X/Y unused)
xorbit_add_board_targets(lcd13 XORBIT_BOARD_PICO_LCD_13)
