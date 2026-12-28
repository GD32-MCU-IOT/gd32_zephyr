# Copyright (c) 2021 ATL-Electronics
# Copyright (c) 2026 GigaDevice Semiconductor Inc.
# SPDX-License-Identifier: Apache-2.0

if(CONFIG_HAS_GD32_HAL)

  string(TOUPPER ${CONFIG_SOC} gd32_soc_uc)

  set(gd32_soc_dir     ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/${CONFIG_SOC_SERIES})

  if(CONFIG_ARM)
    set(gd32_soc_sys_dir   ${gd32_soc_dir}/cmsis/gd/${CONFIG_SOC_SERIES})
  elseif(CONFIG_RISCV)
    set(gd32_soc_sys_dir   ${gd32_soc_dir}/riscv)
    zephyr_include_directories(${gd32_soc_dir}/riscv/drivers)
  endif()

  set(gd32_std_dir     ${gd32_soc_dir}/standard_peripheral)
  set(gd32_usbhs_dir   ${gd32_soc_dir}/usbhs_library)
  set(gd32_std_src_dir ${gd32_std_dir}/source)

  zephyr_library_named(hal_gigadevice)

  zephyr_compile_definitions(${gd32_soc_uc})

  # The header files of GigaDevice firmware are reference HXTAL_VALUE.
  # The HXTAL_VALUE has the possibility of being referenced from any files
  # via that header files.
  # Therefore, we need to define HXTAL_VALUE for all compilations.
  if(${CONFIG_GD32_HXTAL_8MHZ})
    zephyr_compile_definitions(HXTAL_VALUE=8000000 HXTAL_VALUE_25M=8000000)
  elseif(${CONFIG_GD32_HXTAL_25MHZ})
    zephyr_compile_definitions(HXTAL_VALUE=25000000 HXTAL_VALUE_8M=25000000)
  endif()

  # Series with a DTS-configured clock tree take HXTAL_VALUE from devicetree
  if(CONFIG_GD32_HXTAL_DT_FREQ)
    zephyr_compile_definitions(HXTAL_VALUE=${CONFIG_GD32_HXTAL_DT_FREQ})
  endif()

  if(CONFIG_GD32_HAS_IRC_32K)
    zephyr_compile_definitions(IRC32K_VALUE=${CONFIG_GD32_LOW_SPEED_IRC_FREQUENCY})
  endif()

  if(CONFIG_GD32_HAS_IRC_40K)
    zephyr_compile_definitions(IRC40K_VALUE=${CONFIG_GD32_LOW_SPEED_IRC_FREQUENCY})
  endif()

  # GD32E50X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32E50X})
    zephyr_compile_definitions(GD32E50X)
    if(${CONFIG_SOC_GD32E507})
      zephyr_compile_definitions(GD32E50X_CL)
    endif()
    if(${CONFIG_SOC_GD32E508})
      zephyr_compile_definitions(GD32E508)
    endif()
  endif()

  # GD32A50X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32A50X})
    zephyr_compile_definitions(GD32A50X)
  endif()

  # GD32C2X1 series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32C2X1})
    zephyr_compile_definitions(GD32C2X1)
  endif()

  # GD32F50X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32F50X})
    zephyr_compile_definitions(GD32F50X)
  endif()

  # GD32E53X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32E53X})
    zephyr_compile_definitions(GD32E53X)
  endif()

  # GD32E51X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32E51X})
    zephyr_compile_definitions(GD32E51X)
    if(${CONFIG_SOC_GD32E517})
      zephyr_compile_definitions(GD32E51X_CL)
    endif()
  endif()

  # GD32H73X_75X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32H73X_75X})
    if(${CONFIG_SOC_GD32H75E})
      zephyr_compile_definitions(GD32H75E)
    else()
      zephyr_compile_definitions(GD32H73X_75X)
    endif()
  endif()

  # GD32H77X_78X HAL headers select NVMC type by device; GD32H77D is the W (7680KB ECNVM) variant
  if(${CONFIG_SOC_SERIES_GD32H77X_78X})
    if(${CONFIG_SOC_GD32H77D})
      zephyr_compile_definitions(GD32H77DXW)
    endif()
  endif()

  # GD32F30X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32F30X})
    if(${CONFIG_SOC_GD32F307})
      zephyr_compile_definitions(GD32F30X_CL)
    elseif(${CONFIG_SOC_GD32F303})
      zephyr_compile_definitions(GD32F30X_HD)
    endif()
  endif()


  # GD32C11X series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32C11X})
    zephyr_compile_definitions(GD32C11X)
  endif()

  # GD32W51X_F5HC series HAL public headers require GD32F5HC definition
  if(${CONFIG_SOC_SERIES_GD32W51X_F5HC})
    zephyr_compile_definitions(GD32F5HC)
    zephyr_compile_definitions(SYS_NS)
  endif()

  # GD32M531 series HAL public headers require extra definitions
  if(${CONFIG_SOC_SERIES_GD32M53X})
    zephyr_compile_definitions(GD32M53X)
  endif()

  # Global includes to be used outside hal_gigadevice
  zephyr_include_directories(${gd32_soc_sys_dir}/include)
  zephyr_include_directories(${gd32_std_dir}/include)
  zephyr_include_directories(${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/include)
  zephyr_include_directories(${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/common_include)

  # GD32 USBHS device library
  zephyr_include_directories_ifdef(CONFIG_USE_GD32_USBHS  ${gd32_usbhs_dir}/driver/Include)
  zephyr_include_directories_ifdef(CONFIG_USE_GD32_USBHS  ${gd32_usbhs_dir}/device/core/Include)
  zephyr_include_directories_ifdef(CONFIG_USE_GD32_USBHS  ${gd32_usbhs_dir}/ustd/common)
  zephyr_include_directories_ifdef(CONFIG_USE_GD32_USBHS  ${gd32_usbhs_dir}/config)


  zephyr_library_sources(${gd32_soc_sys_dir}/source/system_${CONFIG_SOC_SERIES}.c)

  zephyr_library_sources_ifdef(CONFIG_USE_GD32_ADC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_adc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_BKP      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_bkp.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CAN      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_can.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CAU      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cau.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CMP      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cmp.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CEC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cec.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CFMU     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cfmu.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CPTIMER  ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cptimer.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CPTIMERW ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cptimerw.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CRC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_crc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CTC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_ctc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_DAC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_dac.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_DBG      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_dbg.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_DCI      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_dci.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_DMA      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_dma.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_ENET     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_enet.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_EVIC     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_evic.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_EXMC     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_exmc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_EXTI     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_exti.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_FMC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_fmc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_FWDGT    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_fwdgt.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_GPIO     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_gpio.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_GPTIMER  ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_gptimer.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_GTOC     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_gtoc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_HAU      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_hau.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_I2C      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_i2c.c)
  # GD32F527 keeps its ADD I2C IP in a separate source; E50x/E51x have it in _i2c.c
  if(CONFIG_SOC_SERIES_GD32F527)
    zephyr_library_sources_ifdef(CONFIG_USE_GD32_I2C      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_i2c_add.c)
  endif()
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_IPA      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_ipa.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_IREF     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_iref.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_MISC     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_misc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_OSPI     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_ospim.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_OSPI     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_ospi.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_QSPI     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_qspi.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_PKCAU    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_pkcau.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_PMU      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_pmu.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_POC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_poc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_RCU      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_rcu.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_RSPDIF   ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_rspdif.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_RTC      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_rtc.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_RTDEC    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_rtdec.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SAI      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_sai.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SDIO     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_sdio.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SHRTIMER ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_shrtimer.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SPI      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_spi.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SVPWM    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_svpwm.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SYSCFG   ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_syscfg.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_TIMER    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_timer.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_TLI      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_tli.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_TMU      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_tmu.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_TRIGSEL  ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_trigsel.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_TRNG     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_trng.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_TSI      ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_tsi.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_UART     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_uart.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USART    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_usart.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_WWDGT    ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_wwdgt.c)

  # For GD32F527
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_HAU       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_hau.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_PKCAU     ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_pkcau.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_SAI       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_sai.c)

  zephyr_library_sources_ifdef(CONFIG_USE_GD32_CAU       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cau.c)
  # GD32F527, GD32G5X3, GD32H73X_75X, GD32L23X, GD32W51X_F5HC have AES/DES/TDES split into separate files
  if(CONFIG_SOC_SERIES_GD32F527
      OR CONFIG_SOC_SERIES_GD32G5X3
      OR CONFIG_SOC_SERIES_GD32H73X_75X
      OR CONFIG_SOC_SERIES_GD32L23X
      OR CONFIG_SOC_SERIES_GD32W51X_F5HC)
    zephyr_library_sources_ifdef(CONFIG_USE_GD32_CAU       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cau_aes.c)
    zephyr_library_sources_ifdef(CONFIG_USE_GD32_CAU       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cau_des.c)
    zephyr_library_sources_ifdef(CONFIG_USE_GD32_CAU       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_cau_tdes.c)
  endif()
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_HAU       ${gd32_std_src_dir}/${CONFIG_SOC_SERIES}_hau.c)

  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USBHS      ${gd32_usbhs_dir}/driver/Source/drv_usb_core.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USBHS      ${gd32_usbhs_dir}/driver/Source/drv_usb_dev.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USBHS      ${gd32_usbhs_dir}/driver/Source/drv_usbd_int.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USBHS      ${gd32_usbhs_dir}/device/core/Source/usbd_core.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USBHS      ${gd32_usbhs_dir}/device/core/Source/usbd_enum.c)
  zephyr_library_sources_ifdef(CONFIG_USE_GD32_USBHS      ${gd32_usbhs_dir}/device/core/Source/usbd_transc.c)

endif()
