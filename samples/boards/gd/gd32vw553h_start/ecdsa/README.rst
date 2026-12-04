.. zephyr:code-sample:: gd32vw553h-start-ecdsa
   :name: GD32VW55X PKCAU ECDSA P-256
   :relevant-api: psa_crypto_api

   Sign and verify ECDSA P-256 with the GD32VW55X public key accelerator (PKCAU).

Overview
********

The PSA Crypto API runs secp256r1 through the TF-PSA-Crypto p256-m driver.
With ``CONFIG_CRYPTO_GD32VW55X_PKCAU_P256`` the build links with
``-Wl,--wrap=p256_<fn>`` so these p256-m functions run on the PKCAU:

* ``p256_ecdsa_sign`` / ``p256_ecdsa_verify``
* ``p256_gen_keypair`` / ``p256_public_from_private`` (k*G)

Application code keeps using :c:func:`psa_sign_hash`, :c:func:`psa_verify_hash`,
:c:func:`psa_generate_key` and :c:func:`psa_export_public_key`. When the PKCAU
cannot be used (engine held by the WiFi stack, timeout, error flag, ECDSA on
A-cut silicon) a call falls back to the original p256-m software, which stays
linked as ``__real_p256_<fn>``.

The sample shows the typical uses with standard PSA calls only:

* Verify the RFC 6979 A.2.5 signature with an imported public key, and reject
  a tampered copy.
* Derive the public key from the RFC 6979 private key.
* Generate a new key pair, sign a SHA-256 hash and verify the signature.

Requirements
************

* GD32VW553H-START board with the ``pkcau`` node enabled (default in the board
  devicetree) and the ``trng`` entropy source.
* ``CONFIG_CRYPTO=y`` and ``CONFIG_MBEDTLS_PSA_P256M_DRIVER_ENABLED=y`` (set in
  ``prj.conf``); the PKCAU support is then enabled automatically.

Notes
*****

* Only randomized ECDSA (``PSA_ALG_ECDSA``) on secp256r1 goes through p256-m;
  deterministic ECDSA and other curves use the Mbed TLS software.
* The vendor WiFi stack drives the PKCAU without this driver's lock. A busy
  engine is detected and the call runs in software, but an operation started
  by WiFi in the middle of a PKCAU call is not prevented.

Building and Running
********************

.. zephyr-app-commands::
   :zephyr-app: samples/boards/gd/gd32vw553h_start/ecdsa
   :board: gd32vw553h_start
   :goals: build flash
   :compact:

Building
========

From the workspace root (the directory containing ``zephyr\`` and
``modules\``), in a ``cmd`` prompt, first point Zephyr at the Nuclei RISC-V
toolchain. This only needs to be done once per shell session.

.. code-block:: console

   set ZEPHYR_TOOLCHAIN_VARIANT=cross-compile
   set CROSS_COMPILE=%CD:\=/%/toolchain-gd32w/toolchain-n/bin/riscv-nuclei-elf-

Then build:

.. code-block:: console

   west build -b gd32vw553h_start -d build-ecdsa zephyr\samples\boards\gd\gd32vw553h_start\ecdsa

The image is written to ``build-ecdsa\zephyr\zephyr.bin``. The toolchain is
recorded in the build directory, so a toolchain change requires a pristine
build (``west build -p always ...``).

Flashing
========

Connect the board through GD-Link, then run:

.. code-block:: console

   west flash -d build-ecdsa

This uses openocd from ``tool-openocd-riscv\bin``, or from ``OPENOCD_DIR``
if it is set, with ``openocd_gdlink.cfg``. It programs the image at
``0x08000000`` and resets the target. Sector erase can take a while; do not
interrupt openocd while it runs.

Sample Output
*************

The console is on UART2 (PA6 TX / PA7 RX, 115200 8N1). The generated public
key and signature differ on every run:

.. code-block:: console

   GD32VW55X PKCAU ECDSA P-256 sample
     SHA-256    af2bdbe1aa9b6ec1e2ade1d694f41fc71a831d0268e9891562113d8a62add1bf
   [PASS] verify RFC 6979 signature
   [PASS] reject tampered signature
   [PASS] public key from private key
   [PASS] generate key pair
     public key 04...
   [PASS] sign
     signature  ...
   [PASS] verify own signature
   All 6 checks passed
