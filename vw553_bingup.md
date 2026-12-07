# GD32VW553H Zephyr 构建/烧录说明

统一用 Zephyr 标准的 `west build` / `west flash`。
设计目标：**工作区解压到任何目录都能直接用**，工具链和 openocd 路径自动推导。

---

## 0. 克隆代码并创建本地分支

在工作区根目录（本文件所在目录）打开 Git Bash，新建 `zephyr` 子目录，完整克隆仓库（包含所有远程分支、标签和提交历史），再创建并切换到本地分支 `my_branch`：

```bash
mkdir zephyr
cd zephyr
git clone https://github.com/GD32-MCU-IOT/gd32_zephyr.git .
git switch -c my_branch --track origin/feature/v4.4.2_gd32vw553
cd ..
```

## 1. 环境准备（一次性）

| 软件 | 要求 | 说明 |
|---|---|---|
| 编译工具链 | 下载 https://github.com/GigaDevice-GD32-MCU/gd32w-tools/releases/download/v1.0.0/toolchain-gd32w.zip | **解压到本目录即零配置**（板级 cmake 默认用 `toolchain-gd32w\toolchain-n\bin`）；放别处才需设环境变量 CROSS_COMPILE（见下）
| 烧录工具   |  下载 https://github.com/GigaDevice-GD32-MCU/gd32w-tools/releases/download/v1.0.0/tool-openocd-riscv.zip | **解压到本目录即零配置**（`west flash` 默认用 `tool-openocd-riscv\bin`）；放别处则把该 bin 目录设进环境变量 OPENOCD_DIR
| CMake | ≥ 3.20 | 官方安装包即可 |
| Ninja | 任意近期版本 | 随 Python 的 `pip install ninja` 也行 |
| Python | ≥ 3.12 | 装完执行下面两条 |

```bat
pip install west
pip install -r <本目录>\zephyr\scripts\requirements.txt
```

装完打开一个**新的**命令行窗口（让 PATH 生效）。

### west init（zip 和 git clone 都要做，一次性）

`.west\` 不入库也不打进 zip。拿到代码并安装 `west` 后，在工作区根目录打开 Git Bash，执行一次本地初始化（不联网）：

```bash
west init -l zephyr
```

不做这步 `west build` / `west flash` 会提示找不到命令。若提示 `already initialized`，说明目录里已有 `.west\`，跳过即可。

**Git 克隆的工作区：只拉取需要的四个模块**

在工作区根目录执行以下命令，按 [`zephyr/west.yml`](zephyr/west.yml) 中指定的仓库和版本联网拉取：

```bash
west update mbedtls mldsa-native tf-psa-crypto hal_gigadevice
```

前三个模块放在 `modules/crypto/` 下，`hal_gigadevice` 放在 `modules/hal/gigadevice/`。
不要执行不带项目名的 `west update`，否则还会拉取清单中其他已启用的项目。
如果使用已自带模块的离线 zip 包，跳过这一步，保留包里的模块。

工具链默认就用工作区内的 `toolchain-gd32w\toolchain-n\bin\`（上表 zip 解压到本目录即可，无需任何设置）。
装在其他位置时先设环境变量（注意结尾有个 `-`，是工具名前缀）：

```bat
set CROSS_COMPILE=C:/你的路径/toolchain-n/bin/riscv-nuclei-elf-
```

未设 CROSS_COMPILE 时，配置阶段会检查默认工具链是否存在，缺失则**立刻报错**并提示解压位置
（`zephyr\boards\gd\gd32vw553h_start\pre_dt_board.cmake`）。

> ⚠️ 如果系统环境变量里早就设了别的 `CROSS_COMPILE`，它会优先生效；要用工作区工具链先 `set CROSS_COMPILE=`。

---

## 2. 编译与烧录

### 编译

在本目录（工作区根）下执行。`-b gd32vw553h_start` 可用 `west config build.board gd32vw553h_start` 设成默认后省略。

```bat
rem 上游 Zephyr WiFi shell 样例（不改样例本身，板级默认值在 SoC 层）
west build -b gd32vw553h_start -d build-shell zephyr\samples\net\wifi\shell

rem 仅 WiFi + shell 固件（含 IPv6/mDNS/NAN USD，不带 BLE/外设片段）
west build -b gd32vw553h_start -d build-wifi_ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble

rem WiFi + BLE + 全部外设组合固件（每个功能一个 -S，按需删减；-p always 保证改了 -S 组合后生效）
west build -p always -b gd32vw553h_start -d build-wifi-ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble -S gd32-ble -S gd32-i2c -S gd32-pwm -S gd32-counter -S gd32-uart -S gd32-spi -S gd32-dma -S gd32-adc

rem AWS IoT 连云固件（用真证书；cmake 参数放在 -- 之后）
west build -b gd32vw553h_start -d build-aws_iot_mqtt zephyr\samples\net\cloud\aws_iot_mqtt -- "-DUSE_DUMMY_CREDS=0"

rem ECDSA 签名与验签样例
west build -b gd32vw553h_start -d build-ecdsa zephyr\samples\boards\gd\gd32vw553h_start\ecdsa

rem Hash 样例
west build -b gd32vw553h_start -d build-hash zephyr\samples\boards\gd\gd32vw553h_start\hash

rem 增量重编（目录已配置过时，只需 -d）
west build -d build-wifi-ble
```

可选片段（snippet，位于 `wifi_ble\snippets\`）：`gd32-ble`、`gd32-i2c`、`gd32-pwm`、`gd32-counter`、
`gd32-uart`、`gd32-spi`、`gd32-dma`、`gd32-adc`。

> - 更换 `-S` 片段组合或换工具链时要加 `-p always`（全新构建），否则旧构建目录里的片段选择不会更新。
> - 命令行里带 `=` 的 cmake 参数在 cmd 下建议加引号（如 `"-DUSE_DUMMY_CREDS=0"`）。

### 烧录（GD-Link）

如果板级 `support` 目录不存在，首次烧录前在工作区根目录的 CMD 中执行：

```bat
mkdir zephyr\boards\gd\gd32vw553h_start\support
```

空目录即可，避免 OpenOCD runner 因找不到该目录报 `WinError 2`。目录已存在就跳过，然后执行：

```bat
west flash -d build-wifi-ble
```

openocd + GD-Link，烧 `zephyr.bin` 到 `0x08000000`（原厂 MBL 已移除）后自动复位，配置在
`zephyr\boards\gd\gd32vw553h_start\board.cmake`。

- openocd 取 `OPENOCD_DIR` 环境变量（目录内需有 `openocd.exe` 和 `openocd_gdlink.cfg`），
  未设则用工作区内 `tool-openocd-riscv\bin`；该路径在 **cmake 配置时**写入 `build-*\zephyr\runners.yaml`，
  改了 `OPENOCD_DIR` 要 `-p always` 重新配置，或临时用 `west flash --openocd <路径>\openocd.exe`。
- 需要 `pyelftools`（`scripts\requirements.txt` 已包含）。
- 只有 bin 文件、没有构建目录时（如交给测试/产线的固件、厂商例程 bin），直接调 openocd：

  ```bat
  tool-openocd-riscv\bin\openocd.exe -f tool-openocd-riscv\bin\openocd_gdlink.cfg -c "program path/to/zephyr.bin 0x08000000 reset exit"
  ```

  路径用 `/`（openocd 的 Tcl 会把 `\` 当转义符）。

### NAN USD（Wi-Fi Aware 免同步服务发现）

由 Kconfig `CONFIG_WIFI_GD32_NAN_USD` 控制，已在 `samples\boards\gd\gd32vw553h_start\wifi_ble\boards\gd32vw553h_start.conf`
中默认打开，该样例的构建（`build-wifi_ble`、`build-wifi-ble`）都会编进 NAN；其他应用需要时在自己的
`prj.conf` 或板级 conf 里加 `CONFIG_WIFI_GD32_NAN_USD=y`。打开后自动给 MSDK 定义 `CFG_NAN_USD`，
不要去改 `wlan_config.h`。

- **前提**：`modules\hal\gigadevice\gd32vw55x\MSDK\lib\` 下须是带 NAN 的 `libwifi.a` / `libwpas.a`，
  否则链接报找不到 `wpas_nan_usd_*` 等符号。
- **关闭**：把上述 conf 里的这一行改成 `CONFIG_WIFI_GD32_NAN_USD=n`，然后删掉对应构建目录重新编译。
- shell 命令（`nan <子命令> -h` 看用法）：

  | 命令 | 说明 |
  |---|---|
  | `nan pub <service> [freq] [ttl] [ssi_hex]` | 发布服务（默认 2437 MHz / 120 s） |
  | `nan sub <service> [freq] [ttl]` | 主动订阅服务 |
  | `nan tx <handle> <peer_id> <peer_mac> <ssi_hex>` | 发 follow-up |
  | `nan cancel <pub\|sub> <id>` | 取消发布/订阅 |
  | `nan flush` | 清除全部 NAN 服务 |
  | `nan prov_wait [freq] [ttl]` | 配网被配方：发布 `gd_prov` 等待 AP 凭据 |
  | `nan prov_send <ssid> [password] [freq]` | 配网配置方：下发 AP 凭据（`NULL` 表示开放 AP） |

---

## 3. 产物与日志在哪

| 用途 | 位置 |
|---|---|
| 固件 | `build-<名字>\zephyr\zephyr.bin`（同目录 `zephyr.elf` 带调试符号） |
| 当前配置 | `build-<名字>\zephyr\.config`（最终生效的全部 Kconfig） |
| 烧录配置 | `build-<名字>\zephyr\runners.yaml`（`west flash` 用的 openocd 路径/参数） |

构建目录名由 `-d` 指定；不同片段组合/不同样例请用不同目录。

---

## 4. 工作原理

### 路径推导

```
工作区根     = ZEPHYR_BASE\..
默认工具链   = 工作区根\toolchain-gd32w\toolchain-n\bin\riscv-nuclei-elf-   （boards\gd\gd32vw553h_start\pre_dt_board.cmake）
默认 openocd  = 工作区根\tool-openocd-riscv\bin                             （boards\gd\gd32vw553h_start\board.cmake）
```

不依赖工作区放在哪个盘、哪个目录——**拷贝/移动整个工作区不影响构建**（已有构建目录需 `-p always`）。

### 配置叠加顺序（Zephyr 标准机制，从低到高）

```
SoC 默认值（soc\gd\gd32\gd32vw55x\Kconfig.defconfig.series：FPU_SHARING、WiFi 线程栈等）
  < 板级 defconfig（boards\gd\gd32vw553h_start\...defconfig）
  < 样例 prj.conf
  < 样例 boards\gd32vw553h_start.conf（板级 overlay）
  < -S 片段带的 conf/overlay
  < 命令行 -D 参数
```

同一符号高层覆盖低层。查"某个配置最终是什么"永远以 `build-*\zephyr\.config` 为准。

### 工具/工具链选择优先级

- 工具链：`-DCROSS_COMPILE=` > 环境变量 `CROSS_COMPILE` > 默认工作区工具链（`ZEPHYR_TOOLCHAIN_VARIANT` 未设时自动用 `cross-compile`）
- openocd：环境变量 `OPENOCD_DIR` > 默认 `tool-openocd-riscv\bin`
- `cmake` / `ninja`：PATH

---

## 5. 常见修改场景

### 加一个新的可选功能

在 `samples\boards\gd\gd32vw553h_start\wifi_ble\snippets\` 下照现有目录新建 `gd32-<feat>\`
（`snippet.yml` + `gd32vw553h_start_<feat>.conf/.overlay`），然后 `west build ... -S gd32-<feat>`。

### 换工具链

```bat
set CROSS_COMPILE=别的工具链前缀
west build -p always -b gd32vw553h_start -d build-wifi_ble zephyr\samples\boards\gd\gd32vw553h_start\wifi_ble
```

### 加临时调试配置

```bat
west build -d build-wifi_ble -- "-DCONFIG_NET_LOG=y" "-DCONFIG_LOG_DEFAULT_LEVEL=4"
```

### 打开 menuconfig

```bat
west build -d build-wifi_ble -t menuconfig
```

---

## 6. 已知的坑（读这节能省你半天）

1. **`-D` 参数会留在 CMakeCache 里**：某构建目录用过 `-DXXX=...` 后，下次不带它重编，**它还在生效**。
   想彻底换配置：`-p always`，或显式 `-DXXX=` 覆盖。不同变体请用不同 `-d` 目录。

2. **系统里残留的 `CROSS_COMPILE`**：它优先于工作区工具链；指向的工具链不对时会在编译期莫名失败，
   先 `set CROSS_COMPILE=` 再 `-p always`。

3. **删不掉 build 目录**（"另一个程序正在使用此文件"）：有终端/编辑器的当前目录还停在里面，
   把相关窗口的目录切走或关掉再删。

4. **AES/证书相关**：`aws_iot_mqtt` 不带参数时就用真证书，`src\creds\` 下必须有 `ca.c/cert.c/key.c`
   （缺失时 configure 会明确报错提示）；只想编译验证可加 `-DUSE_DUMMY_CREDS=1` 用 `dummy.c` 假证书。
   该值会留在 CMakeCache 里，同一构建目录切回真证书要显式 `-DUSE_DUMMY_CREDS=0`。

5. **串口里出现 `�[1;32m` 之类字符**：是 shell 的 ANSI 颜色码（ESC 不可见），换支持 ANSI 的终端（PuTTY/Tera Term/MobaXterm），
   或在 shell 里 `shell colors off`。

---

## 7. 目录结构速查

```
<工作区根>\
├── zephyr\                ← Zephyr 仓库（内核/驱动/样例）
├── modules\               ← hal_gigadevice 等模块（勿删！）
├── toolchain-gd32w\       ← 编译工具链（默认）
├── tool-openocd-riscv\    ← 烧录工具（默认）
├── .west\                 ← west init -l zephyr 生成的工作区元数据（勿删）
└── build-*\               ← 各构建产物目录（可随时删除重建）
```
