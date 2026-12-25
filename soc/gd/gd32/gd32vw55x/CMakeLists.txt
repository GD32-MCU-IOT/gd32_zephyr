# SPDX-License-Identifier: Apache-2.0

# GD32VW55x uses a Nuclei core with the Bitmanip (B) and DSP (P) extensions.
# Zephyr's Kconfig-driven -march assembly cannot express these (there is no
# RISCV_ISA_EXT_B or DSP option), so override -march with the full string that
# matches the vendor prebuilt libraries (MSDK/lib/lib*.a carry
# Tag_RISCV_arch "rv32i2p0_m2p0_a2p0_f2p0_c2p0_b1p0_p0p94"). GCC/Nuclei take
# the LAST -march on the command line, so appending ours here overrides the
# Kconfig-assembled one. Mirrors how soc/openisa/rv32m1 handles its custom
# PULP extension.
# Remaining vendor CFLAGS (-mcmodel=medlow -msave-restore -msmall-data-limit=8)
# are kept identical to the official GD32VW55x SDK build.
zephyr_compile_options(
  -march=rv32imafcbp
  -mcmodel=medlow
  -msave-restore
  -msmall-data-limit=8
)

# The link step is driven by gcc, which picks the multilib variant of libgcc/
# libm from -march/-mabi. zephyr_compile_options() above only affects compile;
# append the same -march/-mabi to the link flags so the linker selects the
# 32-bit rv32imafcbp/ilp32f libraries (otherwise it defaults to rv64 and pulls
# in ELFCLASS64 libm.a/libgcc.a, which mismatch the 32-bit objects).
zephyr_link_libraries(
  -march=rv32imafcbp
  -mabi=ilp32f
  -mcmodel=medlow
)

# The -nostdlib link bypasses gcc's multilib search, so bare -lgcc/-lm resolve
# to the rv64 archives; use the rv32imafcbp/ilp32f ones, placed after the
# vendor blobs (librf.a needs log10) by Zephyr's std-library link order.
foreach(lib gcc m)
  execute_process(
    COMMAND ${CMAKE_C_COMPILER} -march=rv32imafcbp -mabi=ilp32f -mcmodel=medlow --print-file-name=lib${lib}.a
    OUTPUT_VARIABLE gd32_lib_${lib}
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
endforeach()
set_property(TARGET linker PROPERTY rt_library ${gd32_lib_gcc})
set_property(TARGET linker PROPERTY math_library ${gd32_lib_m})
get_property(gd32_link_order TARGET linker PROPERTY link_order_library)
if(NOT "math" IN_LIST gd32_link_order)
  set_property(TARGET linker PROPERTY link_order_library math ${gd32_link_order})
endif()

zephyr_sources(entry.S)
zephyr_sources(soc.c)
zephyr_sources(soc_irq.S)
zephyr_sources(gd32_heap.c)

# sys_* OS abstraction for vendor code: the WiFi/BLE blobs and the HAL
# raw-flash API (sys_enter/exit_critical) behind the flash driver.
if(CONFIG_GD32VW55X_WIRELESS_COMMON OR CONFIG_SOC_FLASH_GD32VW55X)
  zephyr_sources(gd32_rtos_shim.c)

  # Shared by drivers/wifi/gd32 (rtos_import.h) and
  # drivers/bluetooth/hci/hci_gd32.c (ble_os_api_t); each driver's own
  # CMakeLists.txt adds its remaining vendor-specific include paths. The vendor
  # tree is vendored in the hal_gigadevice module (gd32vw55x/MSDK).
  zephyr_include_directories(
    ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/gd32vw55x/MSDK/macsw/import
    ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/gd32vw55x/MSDK/util/include
  )
endif()

if(CONFIG_GD32VW55X_WIRELESS_COMMON)
  zephyr_sources(gd32_dbg_shim.c)
endif()

zephyr_include_directories(.)

# Entry must be first after the header gap: after rom_start_offset.ld ("0x0"),
# before the RISC-V vector table ("0x0vectors").
zephyr_linker_sources(ROM_START SORT_KEY 0x0init init.ld)

if(CONFIG_GD32VW55X_ROM_BOOT)
  # config_gdm32.h is the layout used by ROM/imgtool; DT must agree with it.
  set(gd32_cfg_h ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/gd32vw55x/config/config_gdm32.h)
  file(STRINGS ${gd32_cfg_h} gd32_cfg_lines REGEX "^#define[ \t]+RE_[A-Z0-9_]+[ \t]+0x")
  foreach(line ${gd32_cfg_lines})
    if(line MATCHES "^#define[ \t]+(RE_[A-Z0-9_]+)[ \t]+(0x[0-9A-Fa-f]+)")
      math(EXPR gd32_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    endif()
  endforeach()

  function(gd32_cfg_expect what actual expected)
    math(EXPR actual "${actual}")
    if(NOT actual EQUAL expected)
      math(EXPR actual "${actual}" OUTPUT_FORMAT HEXADECIMAL)
      math(EXPR expected "${expected}" OUTPUT_FORMAT HEXADECIMAL)
      message(FATAL_ERROR "GD32VW55X_ROM_BOOT: ${what} is ${actual} but ${gd32_cfg_h} "
                          "requires ${expected}")
    endif()
  endfunction()

  if(gd32_RE_MBL_OFFSET EQUAL 0)
    message(FATAL_ERROR "GD32VW55X_ROM_BOOT: RE_MBL_OFFSET is 0x0 in ${gd32_cfg_h}; "
                        "ROM secure boot needs the MBL slot after sys_setting")
  endif()
  gd32_cfg_expect("CONFIG_FLASH_LOAD_OFFSET (zephyr,code-partition)"
                  ${CONFIG_FLASH_LOAD_OFFSET} ${gd32_RE_MBL_OFFSET})
  gd32_cfg_expect("CONFIG_ROM_START_OFFSET" ${CONFIG_ROM_START_OFFSET} ${gd32_RE_VTOR_ALIGNMENT})
  math(EXPR gd32_mbl_max "${gd32_RE_SYS_STATUS_OFFSET} - ${gd32_RE_MBL_OFFSET}")
  math(EXPR gd32_load_size "${CONFIG_FLASH_LOAD_SIZE}")
  if(gd32_load_size EQUAL 0 OR gd32_load_size GREATER gd32_mbl_max)
    message(FATAL_ERROR "GD32VW55X_ROM_BOOT: zephyr,code-partition must not reach "
                        "RE_SYS_STATUS_OFFSET (max size ${gd32_mbl_max})")
  endif()

  dt_nodelabel(node NODELABEL sys_status_partition)
  if(DEFINED node)
    dt_reg_addr(addr PATH ${node})
    math(EXPR addr "${addr}")
    if(addr GREATER_EQUAL gd32_RE_FLASH_BASE)
      math(EXPR addr "${addr} - ${gd32_RE_FLASH_BASE}")
    endif()
    gd32_cfg_expect("sys_status_partition offset" ${addr} ${gd32_RE_SYS_STATUS_OFFSET})
  endif()

  set_target_properties(zephyr_property_target PROPERTIES
    SIGNING_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/gd32_mbl_sign.cmake)
endif()

set(SOC_LINKER_SCRIPT ${ZEPHYR_BASE}/include/zephyr/arch/riscv/common/linker.ld CACHE INTERNAL "")
