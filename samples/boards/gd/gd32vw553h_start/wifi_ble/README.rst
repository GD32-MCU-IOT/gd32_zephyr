.. zephyr:code-sample:: gd32vw553h-start-wifi-ble
   :name: GD32VW553H-START WiFi + BLE shell

   Shell-driven WiFi, BLE and on-chip peripheral bring-up firmware.

Overview
********

Interactive shell firmware for the GD32VW553H-START board: WiFi (STA/AP,
DHCP, IPv6, mDNS, NAN USD), BLE and the SoC peripherals. Board settings are
in ``boards/gd32vw553h_start.conf``. BLE and each peripheral are optional
snippets under ``snippets/``:

* ``gd32-ble``, ``gd32-i2c``, ``gd32-pwm``, ``gd32-counter``, ``gd32-uart``,
  ``gd32-spi``, ``gd32-dma`` (``dma_m2m`` command), ``gd32-adc``

``gd32-uart`` adds the ``uart_loop`` command.

Building
********

.. zephyr-app-commands::
   :zephyr-app: samples/boards/gd/gd32vw553h_start/wifi_ble
   :board: gd32vw553h_start
   :west-args: -S gd32-ble -S gd32-i2c -S gd32-pwm -S gd32-counter -S gd32-uart -S gd32-spi -S gd32-dma -S gd32-adc
   :goals: build flash
