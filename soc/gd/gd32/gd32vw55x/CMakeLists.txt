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

if(CONFIG_GD32VW55X_WIRELESS_COMMON)
  zephyr_sources(gd32_rtos_shim.c gd32_dbg_shim.c)

  # Shared by drivers/wifi/gd32 (rtos_import.h) and
  # drivers/bluetooth/hci/hci_gd32.c (ble_os_api_t); each driver's own
  # CMakeLists.txt adds its remaining vendor-specific include paths. The vendor
  # tree is vendored in the hal_gigadevice module (gd32vw55x/MSDK).
  zephyr_include_directories(
    ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/gd32vw55x/MSDK/macsw/import
    ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/gd32vw55x/MSDK/util/include
  )
endif()

zephyr_include_directories(.)

zephyr_linker_sources(ROM_START SORT_KEY 0x0 init.ld)

set(SOC_LINKER_SCRIPT ${ZEPHYR_BASE}/include/zephyr/arch/riscv/common/linker.ld CACHE INTERNAL "")
