# 构建与测试

[返回首页](../README.md) · [安装和串口设置](SETUP.md) · [自动化示例](AUTOMATION.md)

下列命令从仓库根目录执行. 离线检查不需要开发板. 已有固件的板子可以通过控制串口或 WiFi 运行单板自检, 无需调试器或对端设备.

## 离线检查

```sh
(cd toolkit && go test -count=1 ./... && go vet ./...)
```

固件通过 [CMakeLists.txt](../CMakeLists.txt) 构建. [app/](../app/) 是 FreeRTOS 应用, [bootloader/](../bootloader/) 负责安装和启动, [shared/](../shared/) 包含公用协议和镜像格式, [BSP/](../BSP/) 包含底层驱动. 链接脚本见 [fsp.ld](../fsp.ld)、[app.ld](../app/app.ld) 和 [bootloader.ld](../bootloader/bootloader.ld). 修改 [网页](../toolkit/web/) 后重新构建并重启上位机, 板子无需更新.

## 单板自检

先启动[工作台](SETUP.md#连接工作台). 测试信号由板子自己产生, 开始前让 P014 (J10-39) 空闲, 拔掉该脚上的外部信号.

1. 打开「信号 → 模拟输出」, 在 DAC 循环波形中选正弦波. 保留模板的 32 个点, 更新速率填 8000 点/秒, 点「开始播放」.
2. 切到示波器, 选择 P014, 设置 64000 S/s、1024 点、上升沿、阈值 1650 mV, 点「单次」.
3. 查看自动测量. 预期周期约 4 ms, 频率约 250 Hz, 一帧约四个周期. [示例截图](images/scope.png)来自同一引脚的 DAC 输出与 ADC 回读.
4. 回到模拟输出点「停止并释放」. 关闭网页不会自动关闭输出.

只想测试控制通道时, 也可以运行[点亮绿灯并回读](AUTOMATION.md#主机流程)的 JSON 示例, 或使用以下只读命令. 示例使用已设置 `RA2L1_PORT` 的控制串口, 走 WiFi 时在子命令前加 `-tcp auto`.

```sh
toolkit/bin/ra2l1 info
toolkit/bin/ra2l1 lab board
toolkit/bin/ra2l1 gpio find "SCI0 RX"
toolkit/bin/ra2l1 memory
toolkit/bin/ra2l1 log status
```

## 可选的实板回归

按需挑选, 运行前停止冲突的任务和轮询. Python 串口脚本需要 pyserial. 用 `python3 -B tools/脚本名.py --help` 查看带参数的测试选项.

| 测试 | 前提和影响 |
| --- | --- |
| `(cd toolkit && RA2L1_LIVE=1 go test -count=1 -run TestLiveSerial)` | 通过控制串口读取信息、CAN 状态和配置 |
| `(cd toolkit && RA2L1_WIFI=1 go test -count=1 -run TestLiveWiFi)` | 发现已联网的板子, 检查网页并发和空闲释放 |
| `(cd toolkit && RA2L1_MEMORY_LIVE=uart go test -count=1 -run TestLiveMemory)` | 清空任务和队列, 反复启停 CAN 与 485, 检查内存归还. WiFi 可把 `uart` 改为 `auto` |
| `python3 -B tools/uart_smoke.py` | 复位并核对板上镜像和本机 `build/app.bin`, 测试串口帧. `--upgrade` 会改写暂存区和 APP, `--debug` 才需要 SWD、Debug 固件、OpenOCD 和 GDB |
| `python3 -B tools/wave_check.py` | J11-1 到 J11-4 保持悬空, 自发自采 UART、I²C、SPI 四种模式、Modbus RTU、PS/2、NEC 和 DHT11/22 时序, 验证解码值、样本范围与 VCD, 支持 `--wifi` |
| `python3 -B tools/lab_smoke.py --pwm-group` | 同时驱动 P100 到 P107、P115、P303、P304、P608. 先断开这些脚的外部接线 |

## 回环与外部总线

- **J10 回环**需要短接 J10-13 (P407) 和 J10-15 (P003). `python3 -B tools/lab_smoke.py --j10-only` 检查 GPIO、脉冲和采集, 加 `--storage` 会追加 ADC 记录. `python3 -B tools/rules_smoke.py` 检查板端等待和控制流, 还需控制串口和 WiFi, 会短暂鸣响.
- **双回环**在 J10 回环基础上短接 J11-2 (P101) 和 J11-3 (P100), 断开对端的驱动. 可运行 `toolkit/bin/ra2l1 run tools/lab_run.json` 或 `python3 -B tools/lab_smoke.py`. 后者会停止总线, 加 `--storage` 会覆盖 EEPROM 配置、复位、追加 ADC 记录和写入测试文件.
- **通信测试**可用任意兼容的第二节点, 参照[总线操作](BUSES.md)收发已知数据. 正常 CAN 发送需要另一正常节点提供 ACK. RS-485 两端的串口参数需一致. 仓库里的 `can_smoke.py` 和 `rs485_smoke.py` 是特定对端的可选适配脚本, 需要另备 H7-TOOL 及其命令行程序, 通过 `--h7` 指定路径.
- **跨扇区记录**使用 `python3 -B tools/bench_smoke.py --clear`. 此项会清空日志并复位, 需要双回环、500 kbit/s CAN 正常节点及 115200 8N1 的 485 测试环境. 有需要保留的数据时先[停止记录并导出](WORKBENCH.md#独立记录).
