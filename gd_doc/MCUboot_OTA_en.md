# GD32VW553H-START: Building and Using ROM Secure Boot + MCUboot + OTA

Sections 1-6 cover the boot chain, building, flashing and signing; section 7 covers OTA (MCUmgr/SMP over UART).

## 1. Boot Chain

```mermaid
flowchart LR
  ROM["ROM<br/>verifies with ROTPK in eFuse"] -->|"reads sys_setting at 0x0<br/>verifies the MBL slot image"| MCU["MCUboot<br/>0x08001000 (entry 0x1200)"]
  MCU -->|"verifies with MCUboot public key<br/>handles upgrades (swap-using-offset)"| APP["App<br/>0x08022000 (entry 0x22200)"]
```

| Stage | Signing tool / key | Description |
|---|---|---|
| ROM → MCUboot | GD imgtool (`modules/hal/gigadevice/gd32vw55x/scripts/imgtool`), by default using the GD **test** key under `scripts/certs/ecdsa256` | The ROM verifies the MCUboot image. After signing, it is merged with sys_setting into `zephyr.sys.bin` |
| MCUboot → App | MCUboot imgtool, by default using `bootloader/mcuboot/root-ec-p256.pem` (**debug** key) | Produces `zephyr.signed.bin` |

## 2. Flash Layout

Defined in `zephyr/boards/gd/gd32vw553h_start/gd32vw553h_start.dts`; it must match `modules/hal/gigadevice/gd32vw55x/config/config_gdm32.h` (checked at build time).

| Region | Offset | Size | Content |
|---|---|---|---|
| sys_setting | 0x0 | 4K | System configuration read by the ROM; included at the start of `zephyr.sys.bin` |
| boot_partition | 0x1000 | 124K | MCUboot (the first 0x200 bytes are the GD image header) |
| sys_status | 0x20000 | 8K | Used by the ROM; must not be overwritten |
| slot0_partition | 0x22000 | 0x1D3000 (467 sectors) | Running App |
| slot1_partition | 0x1F5000 | 0x1D4000 (468 sectors) | Upgrade image (one sector larger than slot0) |
| storage_partition | 0x3CA000 | 196K | NVS / settings |
| nvds_partition | 0x3FB000 | 20K | WiFi/BLE data |

## 3. Preparation

- The MCUboot source lives in `bootloader/mcuboot` (`west update mcuboot`). This directory is in `.gitignore`; no code changes are needed.
- Python dependencies (MCUboot imgtool): `pip install -r bootloader/mcuboot/scripts/requirements.txt`.

## 4. Building

From the `zephyr_base\zephyr` directory:

```cmd
west build --sysbuild -p always -b gd32vw553h_start -d build-mcuboot zephyr/samples/hello_world
```

To build another application, replace `zephyr/samples/hello_world` in the command with that application's path.

`--sysbuild` also builds MCUboot and signs the App. Without it, only the App is built, linked at 0x08000000, and it cannot be used on boards with secure boot enabled (see section 9).

One build produces two images:

| Image | Output file | Flash address |
|---|---|---|
| MCUboot | `build-mcuboot/mcuboot/zephyr/zephyr.sys.bin` | 0x08000000 |
| App | `build-mcuboot/hello_world/zephyr/zephyr.signed.bin` | 0x08022000 |

Expected build warnings:
- `GD32VW55x: signing with the vendor TEST keys ...`: MCUboot is signed with the GD test key.
- `Using default MCUboot signing key file ...`: the App is signed with the MCUboot debug key.

To build the WiFi/BLE sample without OTA, run this from the west workspace root:

```cmd
west build --sysbuild -p always -b gd32vw553h_start -d build-mcuboot-wifi-ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble -- -Dwifi_ble_SNIPPET=gd32-ble
```

## 5. Flashing

### 5.1 Using west (recommended)

```cmd
west flash -d build-mcuboot
```

sysbuild flashes in order: first `zephyr.sys.bin` to 0x08000000, then `zephyr.signed.bin` to 0x08022000. It uses GD-Link + the `tool-openocd-riscv` in the workspace.

To update only the App:

```cmd
west flash -d build-mcuboot --domain hello_world
```

### 5.2 Booting

On boards with secure boot enabled, the board does not boot properly after an openocd reset; **press the reset button on the board** after flashing. The serial log (115200) should be:

```
ALW: ECDSA256 Cert verified OK.
ALW: Validate MBL Cert and Image OK.
*** Booting MCUboot v2.4.0 ***
I: Starting bootloader
...
I: Bootloader chainload address offset: 0x22000
I: Jumping to the first image slot
*** Booting Zephyr OS build ... ***
Hello World! gd32vw553h_start/gd32vw553
```

## 6. Signing Keys and Version Numbers

Both levels of keys must be replaced before mass production.

| Purpose | Command-line argument | Description |
|---|---|---|
| GD signing key directory (ROM verifies MCUboot) | `-Dmcuboot_CONFIG_GD32VW55X_MBL_SIGN_KEY_DIR=D:/keys/gd` | The directory must contain `rot-key.pem`, `mbl-key.pem` and `mbl-cert.pem`; if not set, the test keys under the HAL `scripts/certs/` are used |
| GD signing algorithm | `-Dmcuboot_CONFIG_GD32VW55X_MBL_SIGN_ED25519=y` | Default is ECDSA P-256 (`..._MBL_SIGN_ECDSA256`); it must match the algorithm of the ROTPK in eFuse, otherwise the board will not boot |
| App signing key (MCUboot verifies App) | `-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=D:/keys/app-ec-p256.pem` | Also built into MCUboot as the verification public key |
| App version | `"-D<app>_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"1.2.3+0\""` | `<app>` is the application directory name, e.g. `hello_world`, `smp_svr`; the inner quotes are required |

- All `-D` arguments go after `--`. The `mcuboot_` prefix applies only to the MCUboot image, the `<app>_` prefix only to the App, and `SB_CONFIG_*` to sysbuild.
- Once these take effect, the build no longer prints the `signing with the vendor TEST keys` / `Using default MCUboot signing key file` warnings.

Full example (cmd):

```cmd
west build --sysbuild -p always -b gd32vw553h_start -d build-mcuboot zephyr/samples/hello_world -- -Dmcuboot_CONFIG_GD32VW55X_MBL_SIGN_KEY_DIR=D:/keys/gd -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=D:/keys/app-ec-p256.pem "-Dhello_world_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"1.2.3+0\""
```

## 7. OTA (MCUmgr / SMP over UART)

### 7.1 Design

- App side: Zephyr MCUmgr (SMP protocol); the image management group writes the new image to slot1, marks it as test and resets.
- MCUboot: after verifying the signature, swaps slot0/slot1 using swap-using-offset and trial-runs the new image; if it is not confirmed, the next reset reverts automatically.
- There is only one upgrade package: `zephyr.signed.bin`.
- Serial port assignment:

| Purpose | UART | Pins | PC side (this machine) |
|---|---|---|---|
| OTA (SMP) | UART1 | PA4 = TX, PA5 = RX | External 3.3V USB-to-serial adapter, COM14 |
| Log (ROM / MCUboot / App) | UART2 | PA6 = TX, PA7 = RX | GD-Link virtual COM port, COM17 |

Wiring: board PA4 → adapter RXD, PA5 → TXD, GND → GND.

### 7.2 Building

Using Zephyr's `smp_svr` as an example, build two versions (v1 for flashing, v2 for upgrading):

```cmd
set CROSS_COMPILE=
west build --sysbuild -p always -b gd32vw553h_start -d build-ota-v1 zephyr/samples/subsys/mgmt/mcumgr/smp_svr -- -DEXTRA_CONF_FILE=serial.conf "-Dsmp_svr_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"1.0.0+0\""
west build --sysbuild -p always -b gd32vw553h_start -d build-ota-v2 zephyr/samples/subsys/mgmt/mcumgr/smp_svr -- -DEXTRA_CONF_FILE=serial.conf "-Dsmp_svr_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"2.0.0+0\""
```

- `serial.conf`: enables `UART_MCUMGR` + `MCUMGR_TRANSPORT_UART`; SMP exclusively owns the UART pointed to by `zephyr,uart-mcumgr`.
- `smp_svr/boards/gd32vw553h_start.overlay`: points `zephyr,uart-mcumgr` to `&uart1` and enables uart1.
- Do not also add `shell.conf`: it makes SMP additionally go through the shell on UART2, mixed with the log.
- The version must include the inner quotes (`\"1.0.0+0\"`), otherwise Kconfig reports `malformed string literal`.

Outputs:

| File | Purpose |
|---|---|
| `build-ota-v1\mcuboot\zephyr\zephyr.sys.bin` | MCUboot, flash to 0x08000000 |
| `build-ota-v1\smp_svr\zephyr\zephyr.signed.bin` | v1 App, flash to 0x08022000 |
| `build-ota-v2\smp_svr\zephyr\zephyr.signed.bin` | v2 App, for OTA upload |

### 7.3 Flashing v1

```cmd
west flash -d build-ota-v1
```

Press the reset button; COM17 shows `Image version: v1.0.0` and `Booting Zephyr`. This setup has no shell, so `uart:~$` does not appear.

### 7.4 PC Tool smpmgr

Install: `pip install --user smpmgr`. Invoke it with `python -m smpmgr`, which does not depend on PATH.

```cmd
python -m smpmgr --port COM14 --baudrate 115200 <command>
```

| Command | Function |
|---|---|
| `os echo <text>` | Echo, checks communication |
| `os reset` | Reset the device |
| `image state-read` | Show version, hash and state of slot0/slot1 |
| `upgrade <file>` | Upload to slot1 → mark test → reset |
| `image upload <file>` | Upload to slot1 only |
| `image state-write <hash>` | Mark the image with this hash in slot1 as test |
| `image state-write --confirm` | Confirm the currently running image |
| `image erase` | Erase slot1 |

The `WARNING ... MCUMgr parameters ... ENOTSUP` at the start of each command can be ignored (smp_svr does not enable `CONFIG_MCUMGR_GRP_OS_MCUMGR_PARAMS`).

### 7.5 Upgrade Procedure

```cmd
:: 1. Check communication
python -m smpmgr --port COM14 --baudrate 115200 os echo hello
:: 2. Upload v2 and mark it test; the device resets and swaps automatically
python -m smpmgr --port COM14 --baudrate 115200 upgrade build-ota-v2\smp_svr\zephyr\zephyr.signed.bin
:: 3. Confirm after COM17 shows v2.0.0 booting; if not confirmed, the next reset reverts to v1
python -m smpmgr --port COM14 --baudrate 115200 image state-write --confirm
:: 4. Check the state
python -m smpmgr --port COM14 --baudrate 115200 image state-read
```

`image state-read` fields: `active` = currently running; `confirmed` = confirmed, will not revert on reset; `pending` = marked, will swap on the next reset.

Key MCUboot log lines on COM17:

| Scenario | Log |
|---|---|
| Upgrade | `Swap type: test` → `Starting swap using offset algorithm.` → `Image version: v2.0.0` |
| Revert | `Swap type: revert` → `Image version: v1.0.0` |
| Confirmed | `Swap type: none` |
| Bad image signature / corrupted image | `E: Image in the secondary slot is not valid!`, keeps running the original version |

Note: do not use `upgrade --format any`; it does not mark the image as test, so MCUboot will not process slot1.

### 7.6 Adding OTA to Your Own App

1. Configuration: follow `smp_svr/prj.conf` + `serial.conf`; at least `CONFIG_MCUMGR`, `CONFIG_MCUMGR_GRP_IMG`, `CONFIG_MCUMGR_GRP_OS`, `CONFIG_IMG_MANAGER`, `CONFIG_STREAM_FLASH`, `CONFIG_FLASH`, `CONFIG_ZCBOR`, `CONFIG_UART_MCUMGR`, `CONFIG_MCUMGR_TRANSPORT_UART`.
2. Devicetree: in the App's `boards/gd32vw553h_start.overlay`, add `zephyr,uart-mcumgr = &uart1;` and enable `&uart1`.
3. Auto-confirm: call `boot_write_img_confirmed()` (`<zephyr/dfu/mcuboot.h>`) after the App passes its startup self-test, otherwise every reset reverts.
4. For large images, enable `CONFIG_IMG_ERASE_PROGRESSIVELY=y` to avoid erasing the whole image area at once with interrupts disabled at the start of the upload.
5. Build with sysbuild and set the version with `-D<app>_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"x.y.z+n\"`.

### 7.7 Troubleshooting

| Symptom | Cause / Fix |
|---|---|
| `'smpmgr' is not recognized as an internal or external command` | Use `python -m smpmgr` |
| smpmgr reports `could not open port` | COM14 is held by another program, such as a serial terminal |
| smpmgr times out, progress 0% | Wrong port (COM17 is the log port); PA4/PA5 not crossed or no common ground; the board is not running the `serial.conf` firmware |
| Upload succeeds but the old version still runs after reset, `Swap type: none` | The image is not marked test; use `image state-write <hash>` |
| `Image in the secondary slot is not valid!` | The signing key does not match the public key built into MCUboot, or the image is corrupted |

See `test_plan/ota/OTA_TEST_PLAN.md` for test cases and `test_plan/ota/OTA_RISKS.md` for the risk assessment.

## 8. Related Files

| File | Purpose |
|---|---|
| `zephyr/boards/gd/gd32vw553h_start/gd32vw553h_start.dts` | Flash partition layout |
| `zephyr/boards/gd/gd32vw553h_start/Kconfig.sysbuild` | sysbuild enables MCUboot and ECDSA P-256 by default |
| `zephyr/boards/gd/gd32vw553h_start/sysbuild.cmake` | Injects the MCUboot image configuration (minimal libc, settings/NVS disabled, 512 sectors) |
| `zephyr/boards/gd/gd32vw553h_start/board.cmake` | MCUboot flash address 0x08000000; App flash address = base address + `FLASH_LOAD_OFFSET` |
| `zephyr/soc/gd/gd32/gd32vw55x/Kconfig` | `GD32VW55X_ROM_BOOT` (enabled by default when building MCUboot) and the GD signing options |
| `zephyr/soc/gd/gd32/gd32vw55x/CMakeLists.txt` | Checks that the partitions match `config_gdm32.h` and hooks up the signing script |
| `zephyr/soc/gd/gd32/gd32vw55x/gd32_mbl_sign.cmake` / `.py` | After the build, signs with GD imgtool and merges sys_setting to produce `zephyr.sys.bin` |
| `modules/hal/gigadevice/gd32vw55x/config/config_gdm32.h` | Layout used by the ROM/imgtool (`RE_MBL_OFFSET`, `RE_SYS_STATUS_OFFSET`, etc.) |
| `zephyr/samples/subsys/mgmt/mcumgr/smp_svr/boards/gd32vw553h_start.overlay` | OTA example: SMP over UART1 |
| `zephyr/soc/gd/gd32/gd32vw55x/soc.c` | `sys_arch_reboot()`, used for the OTA reset |
| `zephyr/drivers/flash/flash_gd32vw55x.c` | Flash driver (reads use memcpy, writes/erases go through the ROM) |

## 9. Notes

- On boards with secure boot enabled (eFuse EFSB burned, ROTPK written), you **must not** flash a plain `zephyr.bin` directly to 0x08000000: after ROM verification fails, the chip enters UART download mode and JTAG can no longer connect; it can only be recovered over UART with GD AllInOneProgrammer. Running any application on such boards requires the sysbuild method in section 4.
- A plain build without `--sysbuild` is still linked at 0x08000000 and is only suitable for boards without secure boot enabled.
- Before flashing, you can check `zephyr.sys.bin`: offset 0x8 holds `GD32` (0x47443332), offset 0x11E0 holds the GD image header magic 0x96F3B83D, and the file size does not exceed 0x20000.
