# SPDX-License-Identifier: Apache-2.0

# MCUboot settings for this board (merged last into the mcuboot image config).
if(SB_CONFIG_BOOTLOADER_MCUBOOT)
  # MCUboot prj.conf selects picolibc, which the Nuclei toolchain lacks.
  set_config_bool(mcuboot CONFIG_MINIMAL_LIBC 1)
  set_config_bool(mcuboot CONFIG_SETTINGS 0)
  set_config_bool(mcuboot CONFIG_NVS 0)
  # Auto sizing needs a soc-nv-flash compatible, which flash0 must not have.
  # slot1 = 0x1d4000 / 4 KiB = 468 sectors.
  set_config_bool(mcuboot CONFIG_BOOT_MAX_IMG_SECTORS_AUTO 0)
  set_config_int(mcuboot CONFIG_BOOT_MAX_IMG_SECTORS 512)
endif()
