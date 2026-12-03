# SPDX-License-Identifier: Apache-2.0

zephyr_library()

# The GD32VW55x WiFi stack (vendor control plane, platform glue, mbedtls subset
# and the prebuilt MAC/PHY/supplicant blobs) is vendored in the hal_gigadevice
# module under modules/hal/gigadevice/gd32vw55x/MSDK. That module also exports
# (globally) the include paths and the LWIP_NO_UNISTD_H / PLATFORM_OS_ZEPHYR
# definitions this Zephyr-facing glue relies on.
#
# This file only builds the Zephyr <-> vendor bridge itself.
zephyr_library_sources(
  gd32_wifi.c
  gd32_wifi_net.c
  gd32_wifi_net_zephyr.c
  gd32_wifi_netif.c
)

if(CONFIG_WIFI_GD32_NAN_USD AND CONFIG_SHELL)
  zephyr_library_sources(gd32_wifi_nan_shell.c)
endif()
