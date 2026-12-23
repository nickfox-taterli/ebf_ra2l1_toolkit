cmake_minimum_required(VERSION 3.16)

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
project(ra2l1 C ASM)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 密钥在本机只生成一次, 清 build 不会换钥匙. 换电脑时记得带走 .keys.
set(FIRMWARE_KEY "${CMAKE_SOURCE_DIR}/.keys/firmware.key" CACHE FILEPATH "16 字节二进制 AES 密钥")
set(APP_VERSION 1 CACHE STRING "APP 的 32 位版本号")
set(PACKER "${CMAKE_SOURCE_DIR}/tools/firmware.py")
if(NOT EXISTS "${FIRMWARE_KEY}")
    if(NOT "${FIRMWARE_KEY}" STREQUAL "${CMAKE_SOURCE_DIR}/.keys/firmware.key")
        message(FATAL_ERROR "找不到指定的 FIRMWARE_KEY")
    endif()
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${PACKER}" --key "${FIRMWARE_KEY}" --init RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "密钥初始化失败")
    endif()
endif()
add_custom_command(OUTPUT firmware_key.inc
    COMMAND "${Python3_EXECUTABLE}" "${PACKER}" --key "${FIRMWARE_KEY}" --header firmware_key.inc
    DEPENDS "${FIRMWARE_KEY}" "${PACKER}" VERBATIM)

set(COMMON_SOURCES
    Core/Source/startup.c
    BSP/ra2l1/ra_clock.c BSP/ra2l1/ra_delay.c BSP/ra2l1/ra_gpio.c BSP/ra2l1/ra_irq.c
    BSP/ra2l1/ra_irq_events.c BSP/ra2l1/ra_sci.c BSP/ra2l1/ra_spi.c BSP/ra2l1/ra_dtc.c
    shared/firmware.c shared/stage.c shared/storage.c shared/protocol.c Middlewares/SFUD/sfud/src/sfud.c)
set(LWESP Middlewares/lwESP/src)
set(THIRD_PARTY
    ${LWESP}/lwesp/lwesp.c
    ${LWESP}/lwesp/lwesp_buff.c
    ${LWESP}/lwesp/lwesp_conn.c
    ${LWESP}/lwesp/lwesp_dhcp.c
    ${LWESP}/lwesp/lwesp_evt.c
    ${LWESP}/lwesp/lwesp_input.c
    ${LWESP}/lwesp/lwesp_int.c
    ${LWESP}/lwesp/lwesp_mem.c
    ${LWESP}/lwesp/lwesp_parser.c
    ${LWESP}/lwesp/lwesp_pbuf.c
    ${LWESP}/lwesp/lwesp_server.c
    ${LWESP}/lwesp/lwesp_sta.c
    ${LWESP}/lwesp/lwesp_threads.c
    ${LWESP}/lwesp/lwesp_timeout.c
    ${LWESP}/lwesp/lwesp_unicode.c
    ${LWESP}/lwesp/lwesp_utils.c
    Middlewares/SFUD/sfud/src/sfud_sfdp.c)
# 关闭 SFUD_ASSERT 后, software_init 的 flash 参数不会用到.
set_source_files_properties(Middlewares/SFUD/sfud/src/sfud.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
set(ARCH -mcpu=cortex-m23 -mthumb -mfloat-abi=soft)

function(add_image name)
    set(elf "${name}.elf")
    set(script "${CMAKE_SOURCE_DIR}/${name}/${name}.ld")
    add_executable(${elf} ${COMMON_SOURCES} ${ARGN})
    target_include_directories(${elf} PRIVATE ${name} shared Core/Include CMSIS/Core/Include
        BSP/ra2l1 BSP/board Middlewares/SFUD/sfud/inc)
    target_compile_definitions(${elf} PRIVATE _RA_CORE=CM23 _RA_ORDINAL=1 _RENESAS_RA_)
    target_compile_options(${elf} PRIVATE ${ARCH} -ffreestanding -std=c99 -ffunction-sections
        -fdata-sections -fsigned-char -Wall -Wextra -Wpointer-arith -Wshadow -Wlogical-op
        -Wfloat-equal -Wunused -Wuninitialized $<IF:$<CONFIG:Debug>,-Og,-Os>)
    target_link_options(${elf} PRIVATE ${ARCH} -L${CMAKE_SOURCE_DIR} -T${script} -Wl,-n -Wl,--gc-sections
        -Wl,-Map=${name}.map -Wl,--no-warn-rwx-segments -Wl,--build-id=none
        -nostartfiles --specs=nano.specs --specs=nosys.specs)
    set_property(TARGET ${elf} APPEND PROPERTY LINK_DEPENDS "${script}" "${CMAKE_SOURCE_DIR}/fsp.ld")
    if(name STREQUAL "bootloader")
        # Debug 保留函数边界, 调试时能停在 bootloader/main.c.
        target_compile_options(${elf} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-flto>)
        target_link_options(${elf} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-Os;-flto>")
        target_compile_definitions(${elf} PRIVATE BOOTLOADER)
        target_include_directories(${elf} PRIVATE "${CMAKE_BINARY_DIR}")
    else()
        set_property(TARGET ${elf} APPEND PROPERTY LINK_DEPENDS "${FIRMWARE_KEY}" "${PACKER}")
        add_custom_command(TARGET ${elf} POST_BUILD
            COMMAND "${Python3_EXECUTABLE}" "${PACKER}" --key "${FIRMWARE_KEY}" --version "${APP_VERSION}"
                    --elf "$<TARGET_FILE:${elf}>" VERBATIM)
    endif()
    add_custom_command(TARGET ${elf} POST_BUILD
        COMMAND arm-none-eabi-objcopy -O ihex "$<TARGET_FILE:${elf}>" ${name}.hex
        COMMAND arm-none-eabi-objcopy --gap-fill 0xff -O binary "$<TARGET_FILE:${elf}>" ${name}.bin
        COMMAND arm-none-eabi-size "$<TARGET_FILE:${elf}>"
        BYPRODUCTS ${name}.bin ${name}.hex VERBATIM)
endfunction()

add_image(bootloader bootloader/main.c bootloader/options.c bootloader/cmac.c
    bootloader/flash.c bootloader/image.c firmware_key.inc)

set(RTOS Middlewares/FreeRTOS)
set(PORT ${RTOS}/portable/GCC/ARM_CM23_NTZ/non_secure)
add_image(app app/main.c app/targets.c app/lab.c app/buses.c app/timing.c app/storage.c app/rules.c app/rule_wait.c app/presets.c app/wave.c app/app_memory.c app/pins.c app/recorder.c app/wifi.c app/can.c app/rs485.c
    BSP/board/board_wifi.c BSP/ports/lwesp_port.c BSP/ports/lwesp_sys_freertos.c ${THIRD_PARTY}
    ${RTOS}/list.c ${RTOS}/queue.c
    ${RTOS}/tasks.c ${PORT}/port.c ${PORT}/portasm.c ${RTOS}/portable/MemMang/heap_4.c)
target_include_directories(app.elf PRIVATE BSP/config BSP/ports ${LWESP}/include ${RTOS}/include ${PORT})

# 日常走 Bootloader. build 目录可改名, 直接拿本次打包的 app.bin.
set(RA2L1_HOST "auto" CACHE STRING "无线升级的板端 IP, auto 在局域网发现唯一设备")
function(add_upgrade target)
    add_custom_target(${target}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/upgrade.py" ${ARGN}
            install "${CMAKE_CURRENT_BINARY_DIR}/app.bin"
        DEPENDS app.elf VERBATIM USES_TERMINAL)
endfunction()
add_upgrade(upgrade)
add_upgrade(upgrade_wifi --host "${RA2L1_HOST}")

# 只有走 SWD 才需要带 ra2l1 驱动的 OpenOCD. 编译和串口/WiFi 升级无需安装.
set(OPENOCD_EXECUTABLE openocd CACHE STRING "带 ra2l1 驱动的 OpenOCD 程序")
set(OPENOCD_SCRIPTS "" CACHE PATH "可选, 指定配套的 OpenOCD 脚本目录")
set(OCD "${OPENOCD_EXECUTABLE}")
if(OPENOCD_SCRIPTS)
    list(APPEND OCD -s "${OPENOCD_SCRIPTS}")
endif()
list(APPEND OCD -f openocd/probe.cfg -f openocd/ra2l1.cfg)
add_custom_target(flash COMMAND ${OCD} -c "program $<TARGET_FILE:app.elf> verify reset exit"
    DEPENDS app.elf WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" VERBATIM USES_TERMINAL)
add_custom_target(flash_bootloader COMMAND ${OCD} -c "program $<TARGET_FILE:bootloader.elf> verify reset exit"
    DEPENDS bootloader.elf WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" VERBATIM USES_TERMINAL)
add_custom_target(flash_factory COMMAND ${OCD} -c "program $<TARGET_FILE:bootloader.elf> verify"
    -c "program $<TARGET_FILE:app.elf> verify reset exit"
    DEPENDS bootloader.elf app.elf WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" VERBATIM USES_TERMINAL)
