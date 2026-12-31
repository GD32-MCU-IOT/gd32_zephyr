.. Copyright (c) 2026 GigaDevice Semiconductor Inc.
.. SPDX-License-Identifier: Apache-2.0

.. zephyr:board:: gd32e535v_eval

Overview
********

The GD32E535V-EVAL board is a hardware platform for prototyping with the
GigaDevice GD32E535VE Arm Cortex-M33 MCU.

The Zephyr board configuration enables the GD32E535VE SoC, USART0 console,
GPIO, I2C, SPI, DMA, pin control, and clock control support.

Hardware
********

The following hardware is described by the current Zephyr board files:

- GD32E535VET7 MCU
- 512 KiB flash; 128 KiB SRAM0 for default RAM and 64 KiB SRAM1 as a separate region
- 8 MHz HXTAL and PLL, with a 252 MHz system clock
- LED1 to LED3 connected to PC9, PC10, and PC11
- WAKEUP key on PA0, USER key on PA2, and TAMPER key on PC13
- USART0 console with TX on PA9 and RX on PA10
- AT24C02 EEPROM on I2C0 (PB8/PB9) at address 0x50; set JP15 and JP16 to I2C
- GD25Q16 SPI NOR flash on SPI3 (PC7/PC8/PB2, CS on PB10); short JP17 pins 1-2
- DMA0, DMA1 and DMAMUX, used by I2C0, SPI3 and USART1
- USART1 on PB7 (TX) and PA3 (RX), disabled by default and enabled from an
  overlay; these pins are shared with the OSPI PSRAM/flash nets

Supported Features
==================

.. zephyr:board-supported-hw::

Serial Port
===========

The default serial console is USART0. The board pin control configuration
connects USART0 TX to PA9 and USART0 RX to PA10. The default baud rate is
115200 bit/s.

SRAM Initialization
===================

The first 64 KiB of SRAM0 has ECC and must be written before it is read. The
SoC early reset hook clears SRAM0 and the ``RCU_RSTSCK`` reset flags when they
report a power-on, brown-out, or low-power reset. ``.noinit`` data, such as the
in-memory coredump, is preserved across warm resets. As a result,
``hwinfo_get_reset_cause()`` does not report power-on, brown-out, or low-power
resets.

Programming and Debugging
*************************

.. zephyr:board-supported-runners::

``west flash`` is supported through pyOCD with GD-Link, or through J-Link.
The required GD32E53x DFP pack is provided by the GigaDevice HAL module.

Build the Zephyr kernel and the :zephyr:code-sample:`hello_world` sample
application:

.. zephyr-app-commands::
   :zephyr-app: samples/hello_world
   :board: gd32e535v_eval
   :goals: build
   :compact:

To flash an image:

.. zephyr-app-commands::
   :zephyr-app: samples/hello_world
   :board: gd32e535v_eval
   :goals: flash
   :compact:

You should see "Hello World! gd32e535v_eval" in your terminal.
