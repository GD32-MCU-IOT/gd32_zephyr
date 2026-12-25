# GD32VW553H Zephyr Build / Flash Guide

Use the standard Zephyr `west build` / `west flash` throughout.
Design goal: **the workspace works out of the box wherever it is extracted**; toolchain and openocd paths are derived automatically.

---

## 1. Environment Setup (one-time)

| Software | Requirement | Notes |
|---|---|---|
| Toolchain | Download https://github.com/GigaDevice-GD32-MCU/gd32w-tools/releases/download/v1.0.0/toolchain-gd32w.zip | **Extract into this directory for zero configuration** (the board cmake defaults to `toolchain-gd32w\toolchain-n\bin`); only if placed elsewhere do you need to set the CROSS_COMPILE environment variable (see below)
| Flash tool | Download https://github.com/GigaDevice-GD32-MCU/gd32w-tools/releases/download/v1.0.0/tool-openocd-riscv.zip | **Extract into this directory for zero configuration** (`west flash` defaults to `tool-openocd-riscv\bin`); if placed elsewhere, set that bin directory in the OPENOCD_DIR environment variable
| CMake | ≥ 3.20 | Official installer is fine |
| Ninja | Any recent version | `pip install ninja` also works |
| Python | ≥ 3.12 | Run the two commands below after installing |

```bat
pip install west
pip install -r <this directory>\zephyr\scripts\requirements.txt
```

After installing, open a **new** command prompt window (so PATH takes effect).

### west init (required for both zip and git clone, one-time)

`.west\` is neither committed nor included in the zip. After getting the code, run this once at the workspace root (purely local, no network access):

```bat
cd <workspace root>
west init -l zephyr
```

Without this step, `west build` / `west flash` will report that the command is not found. If it reports `already initialized`, the directory already has `.west\`; just skip it.

> ⚠️ **Do NOT run `west update`** — it fetches upstream modules from the internet,
> which always fails offline and may conflict with the locally adapted hal_gigadevice. All modules are already bundled.

By default the toolchain inside the workspace, `toolchain-gd32w\toolchain-n\bin\`, is used (just extract the zip from the table above into this directory; no settings needed).
If installed elsewhere, set the environment variable first (note the trailing `-`; it is the tool name prefix):

```bat
set CROSS_COMPILE=C:/your/path/toolchain-n/bin/riscv-nuclei-elf-
```

When CROSS_COMPILE is not set, the configure stage checks whether the default toolchain exists, and if missing **fails immediately** with a hint about where to extract it
(`zephyr\boards\gd\gd32vw553h_start\pre_dt_board.cmake`).

> ⚠️ If a different `CROSS_COMPILE` is already set in your system environment variables, it takes precedence; to use the workspace toolchain, run `set CROSS_COMPILE=` first.

---

## 2. Build and Flash

### Build

Run from this directory (the workspace root). `-b gd32vw553h_start` can be omitted after setting it as the default with `west config build.board gd32vw553h_start`.

```bat
rem Upstream Zephyr WiFi shell sample (sample itself unchanged; board defaults live in the SoC layer)
west build -b gd32vw553h_start -d build-shell zephyr\samples\net\wifi\shell

rem WiFi + shell only firmware (includes IPv6/mDNS/NAN USD, no BLE/peripheral snippets)
west build -b gd32vw553h_start -d build-wifi_ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble

rem WiFi + BLE + all peripherals firmware (one -S per feature, remove as needed; -p always ensures -S changes take effect)
west build -p always -b gd32vw553h_start -d build-wifi-ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble -S gd32-ble -S gd32-i2c -S gd32-pwm -S gd32-counter -S gd32-uart -S gd32-spi -S gd32-dma -S gd32-adc

rem AWS IoT cloud firmware (real certificates; cmake arguments go after --)
west build -b gd32vw553h_start -d build-aws_iot_mqtt zephyr\samples\net\cloud\aws_iot_mqtt -- "-DUSE_DUMMY_CREDS=0"

rem Incremental rebuild (directory already configured, only -d needed)
west build -d build-wifi-ble
```

Optional snippets (located in `wifi_ble\snippets\`): `gd32-ble`, `gd32-i2c`, `gd32-pwm`, `gd32-counter`,
`gd32-uart`, `gd32-spi`, `gd32-dma`, `gd32-adc`.

> - When changing the `-S` snippet combination or switching toolchains, add `-p always` (pristine build); otherwise the snippet selection in the old build directory will not be updated.
> - In cmd, it is recommended to quote cmake arguments containing `=` (e.g. `"-DUSE_DUMMY_CREDS=0"`).

### Flash (GD-Link)

```bat
west flash -d build-wifi-ble
```

Uses openocd + GD-Link to flash `zephyr.bin` to `0x08000000` (the vendor MBL has been removed) and then resets automatically. Configured in
`zephyr\boards\gd\gd32vw553h_start\board.cmake`.

- openocd is taken from the `OPENOCD_DIR` environment variable (the directory must contain `openocd.exe` and `openocd_gdlink.cfg`);
  if unset, the workspace `tool-openocd-riscv\bin` is used. This path is written into `build-*\zephyr\runners.yaml` **at cmake configure time**,
  so after changing `OPENOCD_DIR`, reconfigure with `-p always`, or temporarily use `west flash --openocd <path>\openocd.exe`.
- Requires `pyelftools` (already included in `scripts\requirements.txt`).
- When you only have a bin file and no build directory (e.g. firmware handed to test/production, vendor example bins), call openocd directly:

  ```bat
  tool-openocd-riscv\bin\openocd.exe -f tool-openocd-riscv\bin\openocd_gdlink.cfg -c "program path/to/zephyr.bin 0x08000000 reset exit"
  ```

  Use `/` in paths (openocd's Tcl treats `\` as an escape character).

### NAN USD (Wi-Fi Aware Unsynchronized Service Discovery)

Controlled by Kconfig `CONFIG_WIFI_GD32_NAN_USD`, enabled by default in `samples\boards\gd\gd32vw553h_start\wifi_ble\boards\gd32vw553h_start.conf`,
so builds of that sample (`build-wifi_ble`, `build-wifi-ble`) all include NAN. Other applications that need it should add
`CONFIG_WIFI_GD32_NAN_USD=y` to their own `prj.conf` or board conf. When enabled, `CFG_NAN_USD` is automatically defined for the MSDK;
do not modify `wlan_config.h`.

- **Prerequisite**: `modules\hal\gigadevice\gd32vw55x\MSDK\lib\` must contain NAN-enabled `libwifi.a` / `libwpas.a`,
  otherwise linking fails with undefined symbols such as `wpas_nan_usd_*`.
- **Disable**: change that line in the conf above to `CONFIG_WIFI_GD32_NAN_USD=n`, then delete the corresponding build directory and rebuild.
- Shell commands (`nan <subcommand> -h` for usage):

  | Command | Description |
  |---|---|
  | `nan pub <service> [freq] [ttl] [ssi_hex]` | Publish a service (default 2437 MHz / 120 s) |
  | `nan sub <service> [freq] [ttl]` | Actively subscribe to a service |
  | `nan tx <handle> <peer_id> <peer_mac> <ssi_hex>` | Send a follow-up |
  | `nan cancel <pub\|sub> <id>` | Cancel a publish/subscribe |
  | `nan flush` | Clear all NAN services |
  | `nan prov_wait [freq] [ttl]` | Provisioning enrollee: publish `gd_prov` and wait for AP credentials |
  | `nan prov_send <ssid> [password] [freq]` | Provisioning configurator: send AP credentials (`NULL` means open AP) |

---

## 3. Where Are the Outputs and Logs

| Purpose | Location |
|---|---|
| Firmware | `build-<name>\zephyr\zephyr.bin` (`zephyr.elf` in the same directory has debug symbols) |
| Current configuration | `build-<name>\zephyr\.config` (all effective Kconfig values) |
| Flash configuration | `build-<name>\zephyr\runners.yaml` (openocd path/arguments used by `west flash`) |

The build directory name is given by `-d`; use different directories for different snippet combinations / samples.

---

## 4. How It Works

### Path derivation

```
Workspace root   = ZEPHYR_BASE\..
Default toolchain = <workspace root>\toolchain-gd32w\toolchain-n\bin\riscv-nuclei-elf-   (boards\gd\gd32vw553h_start\pre_dt_board.cmake)
Default openocd   = <workspace root>\tool-openocd-riscv\bin                             (boards\gd\gd32vw553h_start\board.cmake)
```

It does not depend on which drive or directory the workspace is in — **copying/moving the whole workspace does not affect builds** (existing build directories need `-p always`).

### Configuration layering order (standard Zephyr mechanism, lowest to highest)

```
SoC defaults (soc\gd\gd32\gd32vw55x\Kconfig.defconfig.series: FPU_SHARING, WiFi thread stacks, etc.)
  < Board defconfig (boards\gd\gd32vw553h_start\...defconfig)
  < Sample prj.conf
  < Sample boards\gd32vw553h_start.conf (board overlay)
  < conf/overlay brought in by -S snippets
  < Command-line -D arguments
```

Higher layers override lower layers for the same symbol. To find out "what a config ends up as", always check `build-*\zephyr\.config`.

### Tool/toolchain selection priority

- Toolchain: `-DCROSS_COMPILE=` > environment variable `CROSS_COMPILE` > default workspace toolchain (`cross-compile` is used automatically when `ZEPHYR_TOOLCHAIN_VARIANT` is unset)
- openocd: environment variable `OPENOCD_DIR` > default `tool-openocd-riscv\bin`
- `cmake` / `ninja`: PATH

---

## 5. Common Modification Scenarios

### Add a new optional feature

Under `samples\boards\gd\gd32vw553h_start\wifi_ble\snippets\`, create `gd32-<feat>\` following the existing directories
(`snippet.yml` + `gd32vw553h_start_<feat>.conf/.overlay`), then `west build ... -S gd32-<feat>`.

### Switch toolchain

```bat
set CROSS_COMPILE=<another toolchain prefix>
west build -p always -b gd32vw553h_start -d build-wifi_ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble
```

### Add temporary debug configuration

```bat
west build -d build-wifi_ble -- "-DCONFIG_NET_LOG=y" "-DCONFIG_LOG_DEFAULT_LEVEL=4"
```

### Open menuconfig

```bat
west build -d build-wifi_ble -t menuconfig
```

---

## 6. Known Pitfalls (reading this section saves you half a day)

1. **`-D` arguments persist in CMakeCache**: once a build directory has used `-DXXX=...`, rebuilding later without it **still applies it**.
   To fully change configuration: use `-p always`, or override explicitly with `-DXXX=`. Use a different `-d` directory per variant.

2. **Leftover `CROSS_COMPILE` in the system**: it takes precedence over the workspace toolchain; if it points to the wrong toolchain, the build fails mysteriously at compile time.
   Run `set CROSS_COMPILE=` first, then `-p always`.

3. **Cannot delete a build directory** ("The process cannot access the file because it is being used by another process"): some terminal/editor's current directory is still inside it;
   change the directory of those windows or close them, then delete.

4. **AES/certificates**: without arguments, `aws_iot_mqtt` uses real certificates, so `src\creds\` must contain `ca.c/cert.c/key.c`
   (configure reports a clear error if they are missing). To only verify compilation, add `-DUSE_DUMMY_CREDS=1` to use the `dummy.c` fake certificates.
   This value persists in CMakeCache; to switch the same build directory back to real certificates, explicitly pass `-DUSE_DUMMY_CREDS=0`.

5. **Characters like `�[1;32m` appear on the serial console**: these are the shell's ANSI color codes (ESC is invisible). Use an ANSI-capable terminal (PuTTY/Tera Term/MobaXterm),
   or run `shell colors off` in the shell.

---

## 7. Directory Structure Quick Reference

```
<workspace root>\
├── zephyr\                ← Zephyr repository (kernel/drivers/samples)
├── modules\               ← hal_gigadevice and other modules (do not delete!)
├── toolchain-gd32w\       ← Toolchain (default)
├── tool-openocd-riscv\    ← Flash tool (default)
├── .west\                 ← Workspace metadata generated by west init -l zephyr (do not delete)
└── build-*\               ← Build output directories (can be deleted and rebuilt at any time)
```
