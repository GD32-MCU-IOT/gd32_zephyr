# GD32VW553H-START：ROM 安全启动 + MCUboot + OTA 的编译与使用

第 1~6 节介绍启动链、编译烧录和签名；第 7 节介绍 OTA（MCUmgr/SMP over UART）。

## 1. 启动链

```mermaid
flowchart LR
  ROM["ROM<br/>用 eFuse 中的 ROTPK 验签"] -->|"读 0x0 的 sys_setting<br/>验证 MBL 槽位镜像"| MCU["MCUboot<br/>0x08001000（入口 0x1200）"]
  MCU -->|"用 MCUboot 公钥验签<br/>处理升级（swap-using-offset）"| APP["App<br/>0x08022000（入口 0x22200）"]
```

| 环节 | 签名工具 / key | 说明 |
|---|---|---|
| ROM → MCUboot | GD imgtool（`modules/hal/gigadevice/gd32vw55x/scripts/imgtool`），默认用 `scripts/certs/ecdsa256` 下的 GD **测试** key | ROM 对Mcuboot镜像验证。签名后与 sys_setting 合并为 `zephyr.sys.bin` |
| MCUboot → App | MCUboot imgtool，默认用 `bootloader/mcuboot/root-ec-p256.pem`（**调试用** key） | 生成 `zephyr.signed.bin` |

## 2. Flash 布局

定义在 `zephyr/boards/gd/gd32vw553h_start/gd32vw553h_start.dts`，必须和 `modules/hal/gigadevice/gd32vw55x/config/config_gdm32.h` 一致（编译时会检查）。

| 区域 | 偏移 | 大小 | 内容 |
|---|---|---|---|
| sys_setting | 0x0 | 4K | ROM 读取的系统配置，包含在 `zephyr.sys.bin` 开头 |
| boot_partition | 0x1000 | 124K | MCUboot（前 0x200 为 GD 镜像头） |
| sys_status | 0x20000 | 8K | ROM 使用，不能被覆盖 |
| slot0_partition | 0x22000 | 0x1D3000（467 个扇区） | 运行中的 App |
| slot1_partition | 0x1F5000 | 0x1D4000（468 个扇区） | 升级镜像（比 slot0 多 1 个扇区） |
| storage_partition | 0x3CA000 | 196K | NVS / settings |
| nvds_partition | 0x3FB000 | 20K | WiFi/BLE 数据 |

## 3. 准备

- MCUboot 源码放在 `bootloader/mcuboot`（`west update mcuboot`）。该目录在 `.gitignore` 中，代码无需修改。
- Python 依赖（MCUboot imgtool）：`pip install -r bootloader/mcuboot/scripts/requirements.txt`。

## 4. 编译

在 `zephyr_base\zephyr` 目录下：

```cmd
west build --sysbuild -p always -b gd32vw553h_start -d build-mcuboot zephyr/samples/hello_world
```

编译其他应用时，把命令中的 `zephyr/samples/hello_world` 替换为该应用的路径。

`--sysbuild` 会同时编出 MCUboot 并给 App 签名；不加则只编 App，链接到 0x08000000，不能用于已开启 secure boot 的板子（见第 9 节）。

一次编译会生成两个镜像：

| 镜像 | 输出文件 | 烧录地址 |
|---|---|---|
| MCUboot | `build-mcuboot/mcuboot/zephyr/zephyr.sys.bin` | 0x08000000 |
| App | `build-mcuboot/hello_world/zephyr/zephyr.signed.bin` | 0x08022000 |

正常的编译警告：
- `GD32VW55x: signing with the vendor TEST keys ...`：MCUboot 用 GD 测试 key 签名。
- `Using default MCUboot signing key file ...`：App 用 MCUboot 调试 key 签名。

编译 WiFi/BLE 示例（不启用 OTA），在 West 工作区根目录运行：

```cmd
west build --sysbuild -p always -b gd32vw553h_start -d build-mcuboot-wifi-ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble -- -Dwifi_ble_SNIPPET=gd32-ble
```

## 5. 烧录

### 5.1 用 west（推荐）

```cmd
west flash -d build-mcuboot
```

sysbuild 按顺序烧录：先把 `zephyr.sys.bin` 烧到 0x08000000，再把 `zephyr.signed.bin` 烧到 0x08022000。使用 GD-Link + 工作区内的 `tool-openocd-riscv`。

只更新 App 时：

```cmd
west flash -d build-mcuboot --domain hello_world
```

### 5.2 启动

已开启 secure boot 的板子，openocd 复位后不能正常启动，烧录后需要**按板上的复位键**。串口日志（115200）应为：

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

## 6. 签名 key 与版本号

量产前两级 key 都必须换掉。

| 用途 | 命令行参数 | 说明 |
|---|---|---|
| GD 签名 key 目录（ROM 验 MCUboot） | `-Dmcuboot_CONFIG_GD32VW55X_MBL_SIGN_KEY_DIR=D:/keys/gd` | 目录需包含 `rot-key.pem`、`mbl-key.pem`、`mbl-cert.pem`；不设置则用 HAL `scripts/certs/` 下的测试 key |
| GD 签名算法 | `-Dmcuboot_CONFIG_GD32VW55X_MBL_SIGN_ED25519=y` | 默认 ECDSA P-256（`..._MBL_SIGN_ECDSA256`）；必须与 eFuse 中 ROTPK 的算法一致，否则板子无法启动 |
| App 签名 key（MCUboot 验 App） | `-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=D:/keys/app-ec-p256.pem` | 同时编进 MCUboot 作为验签公钥 |
| App 版本号 | `"-D<app>_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"1.2.3+0\""` | `<app>` 为应用目录名，如 `hello_world`、`smp_svr`；必须带内层引号 |

- 所有 `-D` 参数放在 `--` 之后；`mcuboot_` 前缀只作用于 MCUboot 镜像，`<app>_` 前缀只作用于 App，`SB_CONFIG_*` 作用于 sysbuild。
- 生效后编译不再打印 `signing with the vendor TEST keys` / `Using default MCUboot signing key file` 警告。

完整示例（cmd）：

```cmd
west build --sysbuild -p always -b gd32vw553h_start -d build-mcuboot zephyr/samples/hello_world -- -Dmcuboot_CONFIG_GD32VW55X_MBL_SIGN_KEY_DIR=D:/keys/gd -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=D:/keys/app-ec-p256.pem "-Dhello_world_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"1.2.3+0\""
```

## 7. OTA（MCUmgr / SMP over UART）

### 7.1 方案

- App 端：Zephyr MCUmgr（SMP 协议），镜像管理组把新镜像写入 slot1，标记 test 后复位。
- MCUboot：验签后按 swap-using-offset 交换 slot0/slot1，新镜像试运行；未确认则下次复位自动回退。
- 升级包只有一份：`zephyr.signed.bin`。
- 串口分工：

| 用途 | 串口 | 引脚 | PC 端（本机） |
|---|---|---|---|
| OTA（SMP） | UART1 | PA4 = TX、PA5 = RX | 外接 3.3V USB 转串口，COM14 |
| 日志（ROM / MCUboot / App） | UART2 | PA6 = TX、PA7 = RX | GD-Link 虚拟串口，COM17 |

接线：板子 PA4 → 转串口 RXD，PA5 → TXD，GND → GND。

### 7.2 编译

以 Zephyr 自带的 `smp_svr` 为例，编译两个版本（v1 烧录用，v2 升级用）：

```cmd
set CROSS_COMPILE=
west build --sysbuild -p always -b gd32vw553h_start -d build-ota-v1 zephyr/samples/subsys/mgmt/mcumgr/smp_svr -- -DEXTRA_CONF_FILE=serial.conf "-Dsmp_svr_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"1.0.0+0\""
west build --sysbuild -p always -b gd32vw553h_start -d build-ota-v2 zephyr/samples/subsys/mgmt/mcumgr/smp_svr -- -DEXTRA_CONF_FILE=serial.conf "-Dsmp_svr_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"2.0.0+0\""
```

- `serial.conf`：打开 `UART_MCUMGR` + `MCUMGR_TRANSPORT_UART`，SMP 独占 `zephyr,uart-mcumgr` 指向的串口。
- `smp_svr/boards/gd32vw553h_start.overlay`：把 `zephyr,uart-mcumgr` 指向 `&uart1` 并打开 uart1。
- 不要再叠加 `shell.conf`：它会让 SMP 另走 UART2 的 shell，与日志混在一起。
- 版本号必须带内层引号（`\"1.0.0+0\"`），否则 Kconfig 报 `malformed string literal`。

产物：

| 文件 | 用途 |
|---|---|
| `build-ota-v1\mcuboot\zephyr\zephyr.sys.bin` | MCUboot，烧到 0x08000000 |
| `build-ota-v1\smp_svr\zephyr\zephyr.signed.bin` | v1 App，烧到 0x08022000 |
| `build-ota-v2\smp_svr\zephyr\zephyr.signed.bin` | v2 App，OTA 上传用 |

### 7.3 烧录 v1

```cmd
west flash -d build-ota-v1
```

按复位键，COM17 出现 `Image version: v1.0.0` 和 `Booting Zephyr`。此方案没有 shell，不会出现 `uart:~$`。

### 7.4 PC 端工具 smpmgr

安装：`pip install --user smpmgr`。用 `python -m smpmgr` 调用，不依赖 PATH。

```cmd
python -m smpmgr --port COM14 --baudrate 115200 <命令>
```

| 命令 | 作用 |
|---|---|
| `os echo <text>` | 回显，检查通信 |
| `os reset` | 复位设备 |
| `image state-read` | 查看 slot0/slot1 的版本、hash、状态 |
| `upgrade <file>` | 上传到 slot1 → 标记 test → 复位 |
| `image upload <file>` | 只上传到 slot1 |
| `image state-write <hash>` | 把 slot1 中该 hash 的镜像标记为 test |
| `image state-write --confirm` | 确认当前运行的镜像 |
| `image erase` | 擦除 slot1 |

每条命令开头的 `WARNING ... MCUMgr parameters ... ENOTSUP` 可以忽略（smp_svr 未开 `CONFIG_MCUMGR_GRP_OS_MCUMGR_PARAMS`）。

### 7.5 升级流程

```cmd
:: 1. 通信检查
python -m smpmgr --port COM14 --baudrate 115200 os echo hello
:: 2. 上传 v2 并标记 test，设备自动复位并交换
python -m smpmgr --port COM14 --baudrate 115200 upgrade build-ota-v2\smp_svr\zephyr\zephyr.signed.bin
:: 3. 等 COM17 出现 v2.0.0 启动后确认；不确认则下次复位回退到 v1
python -m smpmgr --port COM14 --baudrate 115200 image state-write --confirm
:: 4. 查看状态
python -m smpmgr --port COM14 --baudrate 115200 image state-read
```

`image state-read` 字段：`active` = 正在运行；`confirmed` = 已确认，复位不回退；`pending` = 已标记，下次复位会 swap。

COM17 上 MCUboot 的关键日志：

| 场景 | 日志 |
|---|---|
| 升级 | `Swap type: test` → `Starting swap using offset algorithm.` → `Image version: v2.0.0` |
| 回退 | `Swap type: revert` → `Image version: v1.0.0` |
| 已确认 | `Swap type: none` |
| 镜像签名错误 / 损坏 | `E: Image in the secondary slot is not valid!`，继续运行原版本 |

注意：不要用 `upgrade --format any`，它不会标记 test，MCUboot 不会处理 slot1。

### 7.6 在自己的 App 中加入 OTA

1. 配置：参照 `smp_svr/prj.conf` + `serial.conf`，至少包括 `CONFIG_MCUMGR`、`CONFIG_MCUMGR_GRP_IMG`、`CONFIG_MCUMGR_GRP_OS`、`CONFIG_IMG_MANAGER`、`CONFIG_STREAM_FLASH`、`CONFIG_FLASH`、`CONFIG_ZCBOR`、`CONFIG_UART_MCUMGR`、`CONFIG_MCUMGR_TRANSPORT_UART`。
2. 设备树：在 App 的 `boards/gd32vw553h_start.overlay` 中加 `zephyr,uart-mcumgr = &uart1;` 并打开 `&uart1`。
3. 自动确认：App 启动自检通过后调用 `boot_write_img_confirmed()`（`<zephyr/dfu/mcuboot.h>`），否则每次复位都会回退。
4. 大镜像建议打开 `CONFIG_IMG_ERASE_PROGRESSIVELY=y`，避免上传开始时一次性关中断擦除整个镜像区。
5. 用 sysbuild 编译，版本号用 `-D<app>_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION=\"x.y.z+n\"` 设置。

### 7.7 常见问题

| 现象 | 原因 / 处理 |
|---|---|
| `'smpmgr' 不是内部或外部命令` | 用 `python -m smpmgr` |
| smpmgr 报 `could not open port` | COM14 被串口助手等程序占用 |
| smpmgr 超时、进度 0% | 连错端口（COM17 是日志口）；PA4/PA5 未交叉或未共地；板上不是 `serial.conf` 版本固件 |
| 上传成功但复位后仍是旧版本，`Swap type: none` | 镜像未标记 test，用 `image state-write <hash>` |
| `Image in the secondary slot is not valid!` | 签名 key 与 MCUboot 内置公钥不一致，或镜像损坏 |

测试用例见 `test_plan/ota/OTA_TEST_PLAN.md`，风险评估见 `test_plan/ota/OTA_RISKS.md`。

## 8. 相关文件

| 文件 | 作用 |
|---|---|
| `zephyr/boards/gd/gd32vw553h_start/gd32vw553h_start.dts` | Flash 分区布局 |
| `zephyr/boards/gd/gd32vw553h_start/Kconfig.sysbuild` | sysbuild 默认打开 MCUboot、ECDSA P-256 |
| `zephyr/boards/gd/gd32vw553h_start/sysbuild.cmake` | 注入 MCUboot 镜像配置（minimal libc、关闭 settings/NVS、扇区数 512） |
| `zephyr/boards/gd/gd32vw553h_start/board.cmake` | MCUboot 烧录地址 0x08000000，App 烧录地址 = 基地址 + `FLASH_LOAD_OFFSET` |
| `zephyr/soc/gd/gd32/gd32vw55x/Kconfig` | `GD32VW55X_ROM_BOOT`（编译 MCUboot 时默认打开）及 GD 签名选项 |
| `zephyr/soc/gd/gd32/gd32vw55x/CMakeLists.txt` | 检查分区与 `config_gdm32.h` 一致，挂上签名脚本 |
| `zephyr/soc/gd/gd32/gd32vw55x/gd32_mbl_sign.cmake` / `.py` | 编译后用 GD imgtool 签名并合并 sys_setting，生成 `zephyr.sys.bin` |
| `modules/hal/gigadevice/gd32vw55x/config/config_gdm32.h` | ROM/imgtool 使用的布局（`RE_MBL_OFFSET`、`RE_SYS_STATUS_OFFSET` 等） |
| `zephyr/samples/subsys/mgmt/mcumgr/smp_svr/boards/gd32vw553h_start.overlay` | OTA 示例：SMP 走 UART1 |
| `zephyr/soc/gd/gd32/gd32vw55x/soc.c` | `sys_arch_reboot()`，OTA 复位用 |
| `zephyr/drivers/flash/flash_gd32vw55x.c` | Flash 驱动（读用 memcpy，写/擦走 ROM） |

## 9. 注意事项

- 已开启 secure boot 的板子（eFuse EFSB 已烧、ROTPK 已写）**不能**直接把普通 `zephyr.bin` 烧到 0x08000000：ROM 验签失败后会进入 UART 下载模式，JTAG 也无法连接，只能用 GD AllInOneProgrammer 通过串口恢复。在这类板子上运行任何应用都要用第 4 节的 sysbuild 方式。
- 不加 `--sysbuild` 的普通编译仍然链接在 0x08000000，只适用于没有开启 secure boot 的板子。
- 烧录前可以检查 `zephyr.sys.bin`：偏移 0x8 处为 `GD32`（0x47443332），偏移 0x11E0 处为 GD 镜像头 magic 0x96F3B83D，文件大小不超过 0x20000。
