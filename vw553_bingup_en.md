# Building and Flashing Zephyr on the GD32VW553H

Use the standard Zephyr `west build` and `west flash` commands. You can extract the workspace anywhere: the build system locates the toolchain and OpenOCD relative to the workspace root.

---

## 0. Clone the Repository and Create a Local Branch

Open Git Bash in the workspace root (the directory containing this guide). Create a `zephyr` subdirectory, clone the full repository with all remote branches, tags, and commit history, then create and switch to the local branch `my_branch`:

```bash
mkdir zephyr
cd zephyr
git clone https://github.com/GD32-MCU-IOT/gd32_zephyr.git .
git switch -c my_branch --track origin/feature/v4.4.2_gd32vw553
cd ..
```

## 1. One-Time Environment Setup

| Software | Requirement | Notes |
|---|---|---|
| Compiler toolchain | [Download toolchain-gd32w.zip](https://github.com/GigaDevice-GD32-MCU/gd32w-tools/releases/download/v1.0.0/toolchain-gd32w.zip) | Extract it into the workspace root for zero-configuration setup. The board's CMake configuration defaults to `toolchain-gd32w\toolchain-n\bin`. If you extract it elsewhere, set `CROSS_COMPILE` as described below. |
| Flashing tool | [Download tool-openocd-riscv.zip](https://github.com/GigaDevice-GD32-MCU/gd32w-tools/releases/download/v1.0.0/tool-openocd-riscv.zip) | Extract it into the workspace root for zero-configuration setup. `west flash` defaults to `tool-openocd-riscv\bin`. If you extract it elsewhere, set `OPENOCD_DIR` to the extracted `bin` directory. |
| CMake | 3.20 or newer | The official installer is sufficient. |
| Ninja | Any recent version | You can also install it with `pip install ninja`. |
| Python | 3.12 or newer | After installing Python, run the two commands below from the workspace root. |

```bat
pip install west
pip install -r zephyr\scripts\requirements.txt
```

Open a **new** terminal after installation so it picks up any `PATH` changes.

### Initialize West (Once for a ZIP or Git Clone)

The `.west\` directory is neither tracked in Git nor included in the ZIP archive. Once you have the source code and have installed `west`, open Git Bash at the workspace root and run this one-time initialization. It does not require network access:

```bash
west init -l zephyr
```

Without initialization, `west build` and `west flash` will not be available. If west reports `already initialized`, the workspace already has a `.west\` directory and you can skip this step.

**Git-cloned workspace: fetch only the four required modules**

Run the following command at the workspace root. It fetches the repositories and revisions specified in [`zephyr/west.yml`](zephyr/west.yml):

```bash
west update mbedtls mldsa-native tf-psa-crypto hal_gigadevice
```

West places the first three modules in `modules/crypto/` and `hal_gigadevice` in `modules/hal/gigadevice/`. Do not run `west update` without project names, as that also fetches the other enabled projects in the manifest. If you are using an offline ZIP that already contains the modules, skip this step and keep the bundled versions.

The toolchain defaults to `toolchain-gd32w\toolchain-n\bin\` in the workspace root. If you install it elsewhere, set the following environment variable in Windows Command Prompt (CMD). Keep the trailing `-`: the value is a tool name prefix.

```bat
set CROSS_COMPILE=C:/your/path/toolchain-n/bin/riscv-nuclei-elf-
```

If `CROSS_COMPILE` is unset, the CMake configuration checks for the default toolchain and immediately reports where to extract it if it is missing. This check is in `zephyr\boards\gd\gd32vw553h_start\pre_dt_board.cmake`.

> An existing `CROSS_COMPILE` environment variable takes precedence over the workspace toolchain. To use the workspace toolchain, first clear the variable with `set CROSS_COMPILE=`.

---

## 2. Build and Flash

### Build

Run these commands from the workspace root in Windows CMD. To make `gd32vw553h_start` the default board, run `west config build.board gd32vw553h_start`. You can then omit `-b gd32vw553h_start`.

```bat
rem Upstream Zephyr Wi-Fi shell sample (unchanged; board defaults are set at the SoC level)
west build -b gd32vw553h_start -d build-shell zephyr\samples\net\wifi\shell

rem Wi-Fi and shell only (includes IPv6, mDNS, and NAN USD; no BLE or peripheral snippets)
west build -b gd32vw553h_start -d build-wifi_ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble

rem Wi-Fi, BLE, and all peripherals (one -S per feature; omit any you do not need)
west build -p always -b gd32vw553h_start -d build-wifi-ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble -S gd32-ble -S gd32-i2c -S gd32-pwm -S gd32-counter -S gd32-uart -S gd32-spi -S gd32-dma -S gd32-adc

rem AWS IoT firmware with real credentials (pass CMake arguments after --)
west build -b gd32vw553h_start -d build-aws_iot_mqtt zephyr\samples\net\cloud\aws_iot_mqtt -- "-DUSE_DUMMY_CREDS=0"

rem ECDSA signing and verification sample
west build -b gd32vw553h_start -d build-ecdsa zephyr\samples\boards\gd\gd32vw553h_start\ecdsa

rem Hash sample
west build -b gd32vw553h_start -d build-hash zephyr\samples\boards\gd\gd32vw553h_start\hash

rem Incremental rebuild (only -d is needed for an already configured build directory)
west build -d build-wifi-ble
```

Optional snippets in `wifi_ble\snippets\`: `gd32-ble`, `gd32-i2c`, `gd32-pwm`, `gd32-counter`, `gd32-uart`, `gd32-spi`, `gd32-dma`, and `gd32-adc`.

- Use `-p always` for a pristine build when changing the toolchain or the set of `-S` snippets. Otherwise, an existing build directory can retain its previous configuration.
- In CMD, quote CMake arguments that contain `=`, for example `"-DUSE_DUMMY_CREDS=0"`.

### Flash with GD-Link

If the board's `support` directory is missing, create it from the workspace root in Windows CMD before flashing for the first time:

```bat
mkdir zephyr\boards\gd\gd32vw553h_start\support
```

An empty directory is sufficient. It prevents the OpenOCD runner from raising `WinError 2` because the directory is missing. If the directory already exists, skip that step and run:

```bat
west flash -d build-wifi-ble
```

OpenOCD uses GD-Link to flash `zephyr.bin` at `0x08000000` and then resets the board. The factory MBL has been removed. The runner is configured in `zephyr\boards\gd\gd32vw553h_start\board.cmake`.

- OpenOCD uses the `OPENOCD_DIR` environment variable when set. That directory must contain `openocd.exe` and `openocd_gdlink.cfg`. Otherwise, the default is `tool-openocd-riscv\bin` in the workspace. CMake records the path in `build-*\zephyr\runners.yaml` at configure time. If you change `OPENOCD_DIR`, reconfigure with `-p always` or temporarily specify the executable with `west flash --openocd <path>\openocd.exe`.
- Flashing requires `pyelftools`, which is included in `scripts\requirements.txt`.
- If you have only a binary and no build directory (for example, a test or production image, or a vendor sample), invoke OpenOCD directly:

  ```bat
  tool-openocd-riscv\bin\openocd.exe -f tool-openocd-riscv\bin\openocd_gdlink.cfg -c "program path/to/zephyr.bin 0x08000000 reset exit"
  ```

  Use `/` in the path passed to `program`; OpenOCD's Tcl interpreter treats `\` as an escape character.

### NAN USD (Wi-Fi Aware Unsynchronized Service Discovery)

`CONFIG_WIFI_GD32_NAN_USD` enables this feature. It is enabled by default in `samples\boards\gd\gd32vw553h_start\wifi_ble\boards\gd32vw553h_start.conf`, so both `build-wifi_ble` and `build-wifi-ble` include NAN. For other applications, set `CONFIG_WIFI_GD32_NAN_USD=y` in `prj.conf` or the board-specific `.conf` file. Enabling this option automatically defines `CFG_NAN_USD` for MSDK. Do not edit `wlan_config.h`.

- **Prerequisite:** `modules\hal\gigadevice\gd32vw55x\MSDK\lib\` must contain NAN-enabled versions of `libwifi.a` and `libwpas.a`. Otherwise, linking fails with undefined symbols such as `wpas_nan_usd_*`.
- **To disable:** Set `CONFIG_WIFI_GD32_NAN_USD=n` in the configuration file above, then remove the corresponding build directory and rebuild.
- Shell commands (run `nan <subcommand> -h` for usage):

  | Command | Description |
  |---|---|
  | `nan pub <service> [freq] [ttl] [ssi_hex]` | Publish a service (defaults: 2437 MHz, 120 s). |
  | `nan sub <service> [freq] [ttl]` | Actively subscribe to a service. |
  | `nan tx <handle> <peer_id> <peer_mac> <ssi_hex>` | Send a follow-up message. |
  | `nan cancel <pub\|sub> <id>` | Cancel a publication or subscription. |
  | `nan flush` | Clear all NAN services. |
  | `nan prov_wait [freq] [ttl]` | On the device being provisioned, publish `gd_prov` and wait for AP credentials. |
  | `nan prov_send <ssid> [password] [freq]` | On the provisioning device, send AP credentials. `NULL` indicates an open AP. |

---

## 3. Build Outputs and Configuration Files

| Purpose | Location |
|---|---|
| Firmware | `build-<name>\zephyr\zephyr.bin`; `zephyr.elf` in the same directory includes debug symbols. |
| Effective configuration | `build-<name>\zephyr\.config` contains all effective Kconfig settings. |
| Flashing configuration | `build-<name>\zephyr\runners.yaml` contains the OpenOCD path and arguments used by `west flash`. |

The `-d` option sets the build directory name. Use separate directories for different samples or snippet combinations.

---

## 4. How It Works

### Path Resolution

```text
Workspace root    = ZEPHYR_BASE\..
Default toolchain = workspace root\toolchain-gd32w\toolchain-n\bin\riscv-nuclei-elf-
                    (boards\gd\gd32vw553h_start\pre_dt_board.cmake)
Default OpenOCD   = workspace root\tool-openocd-riscv\bin
                    (boards\gd\gd32vw553h_start\board.cmake)
```

The build is independent of the drive or directory containing the workspace. If you move or copy the entire workspace, use `-p always` for any existing build directories.

### Configuration Precedence (Lowest to Highest)

```text
SoC defaults (soc\gd\gd32\gd32vw55x\Kconfig.defconfig.series: FPU_SHARING, Wi-Fi thread stacks, etc.)
  < board defconfig (boards\gd\gd32vw553h_start\...defconfig)
  < sample prj.conf
  < sample boards\gd32vw553h_start.conf (board-specific configuration)
  < configuration and overlays from -S snippets
  < command-line -D arguments
```

Higher-priority settings override lower-priority settings for the same symbol. Check `build-*\zephyr\.config` for the effective value.

### Tool and Toolchain Selection

- Toolchain: `-DCROSS_COMPILE=` > the `CROSS_COMPILE` environment variable > the default workspace toolchain. If `ZEPHYR_TOOLCHAIN_VARIANT` is unset, the build uses `cross-compile`.
- OpenOCD: the `OPENOCD_DIR` environment variable > the default `tool-openocd-riscv\bin`.
- `cmake` and `ninja`: resolved through `PATH`.

---

## 5. Common Changes

### Add an Optional Feature

Following the existing examples, create a `gd32-<feat>\` directory under `samples\boards\gd\gd32vw553h_start\wifi_ble\snippets\`. Add `snippet.yml` and the relevant `gd32vw553h_start_<feat>.conf` or `.overlay` files, then use `west build ... -S gd32-<feat>`.

### Switch Toolchains

Set `CROSS_COMPILE` to the prefix of the toolchain you want to use, then run a pristine build:

```bat
set CROSS_COMPILE=C:/your/path/toolchain-n/bin/riscv-nuclei-elf-
west build -p always -b gd32vw553h_start -d build-wifi_ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble
```

### Add Temporary Debug Settings

```bat
west build -d build-wifi_ble -- "-DCONFIG_NET_LOG=y" "-DCONFIG_LOG_DEFAULT_LEVEL=4"
```

### Open menuconfig

```bat
west build -d build-wifi_ble -t menuconfig
```

---

## 6. Common Pitfalls

1. **`-D` arguments persist in the CMake cache.** If you pass `-DXXX=...` for a build directory, the value remains effective when you rebuild without the argument. Use `-p always` to reset the build, or explicitly override the setting with `-DXXX=`. Use separate `-d` directories for different variants.
2. **A leftover `CROSS_COMPILE` overrides the workspace toolchain.** If it points to the wrong toolchain, compilation can fail. Clear it with `set CROSS_COMPILE=` and rebuild with `-p always`.
3. **A build directory cannot be deleted because it is in use.** A terminal or editor may still have its working directory inside it. Change directories or close the affected windows before deleting it.
4. **AWS IoT credentials.** `aws_iot_mqtt` uses real credentials by default and requires `ca.c`, `cert.c`, and `key.c` in `src\creds\`. If they are missing, CMake reports an error at configure time. To check compilation only, use `-DUSE_DUMMY_CREDS=1` to build with `dummy.c`. This setting persists in the CMake cache; explicitly pass `-DUSE_DUMMY_CREDS=0` to switch back to real credentials in the same build directory.
5. **The serial terminal shows characters like `ESC[1;32m`.** These are ANSI color sequences from the shell. Use a terminal that supports ANSI, such as PuTTY, Tera Term, or MobaXterm, or run `shell colors off` in the device shell.

---

## 7. Workspace Layout

```text
<workspace root>\
|-- zephyr\              Zephyr repository (kernel, drivers, and samples)
|-- modules\             Modules, including hal_gigadevice (do not delete)
|-- toolchain-gd32w\     Default compiler toolchain
|-- tool-openocd-riscv\  Default flashing tool
|-- .west\               Workspace metadata created by west init -l zephyr (do not delete)
`-- build-*\             Build outputs (can be deleted and regenerated)
```
