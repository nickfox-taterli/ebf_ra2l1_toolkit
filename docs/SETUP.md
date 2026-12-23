# 安装、配网与固件升级

[返回首页](../README.md) · [连接工作台](#连接工作台) · [首次写入固件](#首次写入固件) · [更新与救援](#更新与救援)

项目适配野火启明 2L1 开发板 (瑞萨 R7FA2L1AB, Cortex-M23). 板上已有 APP 时, 用板载 USB 串口就能开始, 无需调试器、额外接线或第二块板. WiFi 功能需要 ESP8266 运行兼容的 ESP-AT 固件. 为其它板型移植时, 请先核对[板级接线](../BSP/board/board_config.h)、时钟和外部 Flash.

## 连接工作台

从仓库根目录执行. Linux 上位机需要 Go 1.22+, 只用标准库, 网页随程序一起构建.

```sh
(cd toolkit && CGO_ENABLED=0 go build -trimpath -o bin/ra2l1 .)
ls -l /dev/serial/by-id/
```

接入板载 USB 串口, 对比插拔前后的设备列表. 如果系统没有 by-id 目录, 也可以从内核日志确认分配的设备节点. 选择有读写权限的控制串口, 保留原板 SCI1 (P501/P502, 2 Mbaud 8N1) 和 WiFi 的 SCI2 (P302/P301) 接线.

```sh
printf '请输入控制串口路径 '
read -r RA2L1_PORT
export RA2L1_PORT
toolkit/bin/ra2l1 info
toolkit/bin/ra2l1
```

看到 `"role":"APP"` 后, 最后一条命令启动 [本机工作台](http://127.0.0.1:28788/). 浏览器连的是运行 Toolkit 的电脑. 另开终端执行命令时, 也要在新终端设置 `RA2L1_PORT`. Go 的 `-device` 和 Python 升级工具的 `--port` 可临时覆盖这个变量. 全局选项放在子命令前.

- 已联网时可用 `toolkit/bin/ra2l1 -tcp auto info` 查询, 用 `toolkit/bin/ra2l1 -tcp auto` 启动工作台. 多块板子时将 `auto` 换成目标板 IPv4 地址.
- 默认 HTTP 只监听本机. 需要从其它设备操作时, 启动服务前指定 `-host 0.0.0.0 -port 28788`. HTTP 没有登录认证或加密, 只在可信网络开放.
- 复位后 CAN、RS-485、TTL 和规则都保持停止. 在网页手动启动需要的通道. 关闭网页不会停止已部署的规则和记录. 可先试[单板自检](TESTING.md#单板自检).

### 配置 WiFi

1. 把板子的控制串口接到运行 Toolkit 的主机, 先结束 Flash 记录. 打开「网络设置 → 板端 WiFi」, 选择热点并输入密码. 跨网段前可先切回 DHCP.
2. 使用固定 IP 时, 填写本网段未占用且在 DHCP 池外的地址、网关和掩码. 保存会短暂中断 WiFi. 用 `toolkit/bin/ra2l1 wifi status` 从串口查看实际地址和连接状态.
3. 在「网络设置 → 连接设备」自动发现或直接填写板子 IP. 顶栏选 WiFi 后, 日常操作只需保持板子供电.

「连接设备」改变上位机的目标, 「板端 WiFi」改写本机串口连接的 ESP8266 设置. 服务在同一局域网通过 UDP 8267 发现设备, 使用 TCP 8266 控制. 手动指定 IP 也会尝试唤醒空闲监听. ESP8266 同时只接一个 TCP 客户端, 多个网页通过同一个 Toolkit 服务共享连接.

也可从串口运行 `python3 tools/upgrade.py wifi-join '热点名'` 并按提示输入密码. `toolkit/bin/ra2l1 wifi dhcp` 恢复自动获取地址, `wifi static IP 网关 掩码` 设置固定地址. 自动化接口见[网络配置](PROTOCOL.md#网络配置). 若用 `wifi-off` 主动关闭了监听, 用 `python3 tools/upgrade.py wifi` 重新打开.

## 首次写入固件

### 从源码构建

固件使用 CMake 3.16+、Ninja、Arm GNU Toolchain (含 newlib-nano 和 binutils)、Python 3、OpenSSL 3 的 `libcrypto`. 项目使用 GCC 14.2.1, 仓库内已包含 CMSIS、FreeRTOS、lwESP 和 SFUD. Python 串口工具另需 pyserial. 编译固件不依赖 Go 或 OpenOCD.

**给已有板子重新构建之前, 先恢复原来的 `.keys/firmware.key`.** 初次配置若找不到默认密钥, 会自动生成新的 16 字节密钥. 每块板上的 Bootloader 只接受同一密钥打包的 APP. 密钥不进 Git, 请单独保留, 也可在配置时用 `-DFIRMWARE_KEY=密钥文件的绝对路径` 指定. 安装已经打包好的 APP 无需密钥.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

### 选择烧录工具

用支持 RA2L1 的烧录工具, 将 `build/bootloader.hex` 和 `build/app.hex` 按文件中的地址写入并校验, 然后复位. 两个镜像同时保留, 写第二个镜像时避免整片擦除. 片内 Code Flash 共 256 KiB, Bootloader 占前 24 KiB, APP 从 `0x6000` 开始, 镜像上限 232 KiB. 只有首次写入、更换 Bootloader 或修复损坏的引导区时才需要外部烧录工具.

如果使用仓库的 SWD 目标, 需要带 `ra2l1` Flash 驱动和 `target/renesas_ra2l1.cfg` 的 OpenOCD 构建. 可用 `-DOPENOCD_EXECUTABLE=程序路径` 和 `-DOPENOCD_SCRIPTS=配套脚本目录` 指定安装位置, 默认使用 PATH 中的 `openocd` 和它自己的脚本搜索路径.

[探针配置](../openocd/probe.cfg) 默认加载 OpenOCD 的通用 CMSIS-DAP 接口. 如果使用其它兼容 SWD 的探针, 或需要在多个设备间选择, 在本地创建 `openocd/probe.local.cfg`, 加载探针对应的接口脚本并按需指定序列号. 这个文件不进 Git. 例如只指定一个 CMSIS-DAP 探针时可用下面的模板, 把占位符换成自己的序列号.

```tcl
source [find interface/cmsis-dap.cfg]
adapter serial <探针序列号>
```

```sh
cmake --build build --target flash_factory
python3 tools/upgrade.py info
```

`flash_factory` 顺序写入两个镜像. 需要单独写入时, `flash` 只写 APP, `flash_bootloader` 只写 Bootloader. VS Code 的[调试配置](../.vscode/launch.json)使用 Cortex-Debug、OpenOCD、gdb-multiarch 和仓库内的 SVD, 通过 PATH 找到工具. CMake 的路径选项只影响 CMake 目标.

## 更新与救援

日常升级 APP 选下面一种方式. 两个 CMake 目标会先构建再安装, 也可使用 VS Code 的「串口升级 APP」或「WiFi 升级 APP」任务.

| 途径 | 从源码构建并升级 | 只安装已打包的镜像 |
| --- | --- | --- |
| 控制串口 | `cmake --build build --target upgrade` | `python3 tools/upgrade.py install build/app.bin` |
| 已联网的 APP | `cmake --build build --target upgrade_wifi` | `python3 tools/upgrade.py --host auto install build/app.bin` |

- 无线安装现成的镜像只需要 Python 标准库. 自动发现多块板时升级工具会退出. 用 `--host 板端IP` 指定设备, 或在配置构建目录时设置 `-DRA2L1_HOST=板端IP`, 改回 `auto` 可恢复自动发现.
- 升级会复位. 先停止采集、保存记录并释放 SPI 从机. WiFi 被占用时先暂停网页监视. 镜像经 W25Q32 末尾 256 KiB 暂存, Bootloader 校验并安装. 主机重连后核对版本、长度及 CMAC. 成功时返回 `'mode': 'app'` 和 `'result': 1`.
- APP 无法正常启动时, 按住 KEY1 复位, 松开 KEY1 后走上表的串口升级. APP 还能响应时也可用 `python3 tools/upgrade.py enter` 进入救援, 用 `python3 tools/upgrade.py run` 复位并尝试正常启动.
