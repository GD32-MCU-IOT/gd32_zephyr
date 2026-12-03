# SPDX-License-Identifier: Apache-2.0

# Vendor openocd (GD-Link): $OPENOCD_DIR, else <workspace>/tool-openocd-riscv/bin
if(DEFINED ENV{OPENOCD_DIR})
  file(TO_CMAKE_PATH "$ENV{OPENOCD_DIR}" GD32_OPENOCD_DIR)
else()
  get_filename_component(GD32_OPENOCD_DIR "${ZEPHYR_BASE}/../tool-openocd-riscv/bin" ABSOLUTE)
endif()

if(CMAKE_HOST_WIN32)
  set(GD32_OPENOCD "${GD32_OPENOCD_DIR}/openocd.exe")
else()
  set(GD32_OPENOCD "${GD32_OPENOCD_DIR}/openocd")
endif()

# Upstream openocd has no GD32VW55x flash support, so prefer the vendor build.
if(EXISTS "${GD32_OPENOCD}")
  set(OPENOCD "${GD32_OPENOCD}" CACHE FILEPATH "openocd executable" FORCE)
endif()

board_runner_args(openocd
  "--config=${GD32_OPENOCD_DIR}/openocd_gdlink.cfg"
  "--file-type=bin"
  "--flash-address=0x08000000"
)

include(${ZEPHYR_BASE}/boards/common/openocd.board.cmake)
