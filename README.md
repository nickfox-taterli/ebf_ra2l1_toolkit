# RA2L1 Toolkit

把野火2L1开发板变成调试工具. 在网页上查引脚、收发 CAN 和串口报文、采集波形, 也可以让脚本和 AI 通过 JSON 接口编排测试. 断开电脑后, 板子仍可执行规则和记录数据.

| [示波器 · 250 Hz](docs/LAB.md#示波器和逻辑分析仪) | [引脚图 · J10](docs/WORKBENCH.md#接线与电平) |
| --- | --- |
| [![板载 DAC 和 ADC 回读波形](docs/images/scope.png)](docs/images/scope.png) | [![引脚位置、电平和占用状态](docs/images/pins.png)](docs/images/pins.png) |

## 快速开始

空板或首次配网见[安装指南](docs/SETUP.md). 板上已有 APP 时, 在 Linux 主机用 Go 1.22+ 构建工作台. 网页已嵌入可执行文件.

```sh
(cd toolkit && CGO_ENABLED=0 go build -trimpath -o bin/ra2l1 .)
toolkit/bin/ra2l1 -tcp auto
```

上面的命令会在局域网发现板子. 走 USB 串口时, 将 `-tcp auto` 换成 `-device 串口路径`. 打开[本机工作台](http://127.0.0.1:28788/), 先试试[板载 DAC 与 ADC 回读](docs/TESTING.md#单板自检), 无需外接信号源.

| [主机流程 · LED](docs/AUTOMATION.md#主机流程) | [逻辑分析仪 · SPI](docs/LAB.md#示波器和逻辑分析仪) |
| --- | --- |
| [![拖动步骤, 检查回读并关灯](docs/images/flow.png)](docs/images/flow.png) | [![四路数字信号与 SPI 收发数据](docs/images/logic.png)](docs/images/logic.png) |

## 更新 APP

已配置[固件工具链和开发密钥](docs/SETUP.md#从源码构建)后, 可以通过板载 Bootloader 更新 APP. 以下命令走 WiFi, 使用控制串口时将 `upgrade_wifi` 换成 `upgrade`.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target upgrade_wifi
```

## 文档

| 想做什么 | 从这里开始 |
| --- | --- |
| 接线、查复用和电平、同时监视多路、写 Flash | [工作台](docs/WORKBENCH.md) · [CAN、RS-485 和 TTL](docs/BUSES.md) |
| 采集模拟或数字波形、输出 PWM、模拟 I²C 和 SPI 设备 | [信号与仪器](docs/LAB.md) |
| 用网页积木、命令行或 HTTP 编排测试 | [主机流程](docs/AUTOMATION.md) · [板端规则](docs/AUTOMATION.md#板端规则) |
| 编译、首次烧录、配网或串口救援 | [安装与升级](docs/SETUP.md) |
| 开发固件或接入自己的上位机 | [内存](docs/MEMORY.md) · [通信协议](docs/PROTOCOL.md) · [测试](docs/TESTING.md) |
