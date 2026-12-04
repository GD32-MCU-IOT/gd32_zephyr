# SPDX-License-Identifier: Apache-2.0

# Loaded before toolchain selection: default to the workspace Nuclei toolchain
# (<workspace>/toolchain-gd32w) unless the user chose one via -D / env.
zephyr_get(ZEPHYR_TOOLCHAIN_VARIANT)
if(NOT DEFINED ZEPHYR_TOOLCHAIN_VARIANT)
  set(ZEPHYR_TOOLCHAIN_VARIANT cross-compile)
endif()

if(ZEPHYR_TOOLCHAIN_VARIANT STREQUAL "cross-compile"
   AND NOT DEFINED CROSS_COMPILE AND NOT DEFINED ENV{CROSS_COMPILE})
  get_filename_component(GD32_TOOLCHAIN_BIN
    "${ZEPHYR_BASE}/../toolchain-gd32w/toolchain-n/bin" ABSOLUTE)

  if(CMAKE_HOST_WIN32)
    set(GD32_GCC "${GD32_TOOLCHAIN_BIN}/riscv-nuclei-elf-gcc.exe")
  else()
    set(GD32_GCC "${GD32_TOOLCHAIN_BIN}/riscv-nuclei-elf-gcc")
  endif()

  if(NOT EXISTS "${GD32_GCC}")
    message(FATAL_ERROR
      "GD32 toolchain not found: ${GD32_GCC}\n"
      "Unzip toolchain-gd32w.zip into the workspace root (next to zephyr/), "
      "or set CROSS_COMPILE=<path>/bin/riscv-nuclei-elf-")
  endif()

  set(CROSS_COMPILE "${GD32_TOOLCHAIN_BIN}/riscv-nuclei-elf-")
endif()
