.. zephyr:code-sample:: gd32vw553h-start-hash
   :name: GD32VW55X HAU SHA-256
   :relevant-api: crypto_hash

   Compute SHA-224/SHA-256 digests with the GD32VW55X hash accelerator (HAU).

Overview
********

This sample uses the Zephyr crypto hash API on the GD32VW55X Hash
Acceleration Unit (HAU) and checks the results against FIPS 180-4 example
vectors. It shows three usage patterns:

* One-shot hashing: :c:func:`hash_begin_session`, :c:func:`hash_compute`,
  :c:func:`hash_free_session`.
* Reusing one session for several independent messages.
* Multipart (streamed) hashing with :c:func:`hash_update`, finished by
  :c:func:`hash_compute`.

The ``sha256_oneshot()`` and ``sha256_multipart()`` helpers in
``src/main.c`` can be copied into an application as-is.

Requirements
************

* GD32VW553H-START board with the ``hau`` node enabled (default in the board
  devicetree).
* ``CONFIG_CRYPTO=y`` (set in ``prj.conf``); the HAU driver is then enabled
  automatically.

Notes
*****

* The HAU supports SHA-224 and SHA-256 only; SHA-384/512 sessions return
  ``-ENOTSUP``.
* A multipart message owns the HAU from its first chunk until
  :c:func:`hash_compute` or :c:func:`hash_free_session`. Always free the
  session on error paths, otherwise other hash users block.
* The vendor WiFi stack also drives the HAU directly and is not yet
  serialized against this driver; avoid hashing while WiFi is connecting.

Building and Running
********************

.. zephyr-app-commands::
   :zephyr-app: samples/boards/gd/gd32vw553h_start/hash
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

   west build -b gd32vw553h_start -d build-hash zephyr\samples\boards\gd\gd32vw553h_start\hash

The image is written to ``build-hash\zephyr\zephyr.bin``. The toolchain is
recorded in the build directory, so a toolchain change requires a pristine
build (``west build -p always ...``).

Flashing
========

Connect the board through GD-Link, then run:

.. code-block:: console

   west flash -d build-hash

This uses openocd from ``tool-openocd-riscv\bin``, or from ``OPENOCD_DIR``
if it is set, with ``openocd_gdlink.cfg``. It programs the image at
``0x08000000`` and resets the target. Sector erase can take a while; do not
interrupt openocd while it runs.

Sample Output
*************

The console is on UART2 (PA6 TX / PA7 RX, 115200 8N1):

.. code-block:: console

   GD32VW55X HAU SHA-256 sample
   [PASS] SHA-256("abc")               ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
   [PASS] SHA-256("")                  e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
   [PASS] SHA-224("abc") #1            23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7
   [PASS] SHA-224("abc") #2            23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7
   [PASS] SHA-256(448-bit) multipart   248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1
   All 5 checks passed

The digests can be cross-checked on a host, e.g. ``echo -n abc | sha256sum``.
