# Copyright (c) 2026 GigaDevice Semiconductor Inc.
# SPDX-License-Identifier: Apache-2.0

set(gd32e53x_pack_dir "${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/${CONFIG_SOC_SERIES}/support")

board_runner_args(pyocd
  "--target=GD32E535VET7"
  "--frequency=4000000"
  "--tool-opt=--pack=${gd32e53x_pack_dir}/GigaDevice.GD32E53x_DFP.1.0.0.pack"
)
board_runner_args(jlink "--device=GD32E535VET7" "--iface=SWD" "--speed=4000")

include(${ZEPHYR_BASE}/boards/common/pyocd.board.cmake)
include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
