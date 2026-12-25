# SPDX-License-Identifier: Apache-2.0

# Signing script (SIGNING_SCRIPT property) for CONFIG_GD32VW55X_ROM_BOOT:
# zephyr.bin -> zephyr.sys.bin (sys_setting + image signed by the vendor imgtool as
# the MBL image), programmed at the flash base.

function(gd32_mbl_sign)
  set(hal ${ZEPHYR_HAL_GIGADEVICE_MODULE_DIR}/gd32vw55x)

  if(NOT CONFIG_BUILD_OUTPUT_BIN)
    message(FATAL_ERROR "GD32VW55x vendor signing requires CONFIG_BUILD_OUTPUT_BIN")
  endif()

  if(CONFIG_GD32VW55X_MBL_SIGN_ED25519)
    set(algo ED25519)
    set(test_key_dir ${hal}/scripts/certs/ed25519)
  else()
    set(algo ECDSA256)
    set(test_key_dir ${hal}/scripts/certs/ecdsa256)
  endif()

  set(key_dir "${CONFIG_GD32VW55X_MBL_SIGN_KEY_DIR}")
  set(password_args)
  if(key_dir STREQUAL "")
    set(key_dir ${test_key_dir})
    message(WARNING "GD32VW55x: signing with the vendor TEST keys in ${key_dir}")
    if(algo STREQUAL "ED25519")
      # Published passphrase of the vendor Ed25519 test keys.
      set(password_args --default-password 12345678)
    endif()
  endif()

  if(CONFIG_GD32VW55X_MBL_SIGN_CERT)
    set(key_args --key ${key_dir}/mbl-key.pem
                 --cert ${key_dir}/mbl-cert.pem --cert-key ${key_dir}/rot-key.pem)
  else()
    set(key_args --key ${key_dir}/rot-key.pem)
  endif()

  set(in ${ZEPHYR_BINARY_DIR}/${KERNEL_BIN_NAME})
  set(out ${ZEPHYR_BINARY_DIR}/${KERNEL_NAME}.sys.bin)

  set_property(GLOBAL APPEND PROPERTY extra_post_build_commands
    COMMAND ${PYTHON_EXECUTABLE} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/gd32_mbl_sign.py
      --imgtool ${hal}/scripts/imgtool/imgtool.py
      --sysset ${hal}/scripts/imgtool/sysset.py
      --gentool ${hal}/scripts/imgtool/gentool.py
      --config ${hal}/config/config_gdm32.h
      --header-size ${CONFIG_ROM_START_OFFSET}
      --algo ${algo}
      ${key_args}
      ${password_args}
      ${in} ${out}
  )
  set_property(GLOBAL APPEND PROPERTY extra_post_build_byproducts ${out})

  # Make west flash program the signed image.
  string(REPLACE "${ZEPHYR_BINARY_DIR}/" "" out_rel ${out})
  set_target_properties(runners_yaml_props_target PROPERTIES bin_file ${out_rel})
endfunction()

gd32_mbl_sign()
