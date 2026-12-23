# 工作台、引脚和存档

[返回首页](../README.md) · [连接设备](SETUP.md) · [串口接线](BUSES.md#ttl-串口) · [自动化](AUTOMATION.md)

串口和 WiFi 共用同一块板上的状态和队列. 下面的示例均从仓库根目录执行.

## 同屏操作

- 顶栏切换日间、夜间或跟随系统. 示波器和逻辑分析仪还可以单独切换波形底色.
- 在 `/workspace.html` 选单窗口、左右分屏、左主右双或四窗口. 每个窗口可选工具、同步状态、全屏或单独打开. 本机保留布局、仪器接线和采样设置, 重新打开时保持停止. 同一条接收队列只在一个窗口读取, 避免互相取走消息.
- 在 `/workspace.html?view=resources` 查看排针占用、GPT、IRQ、DTC、空闲堆和任务栈. 页面可见时每两秒刷新. 用 `toolkit/bin/ra2l1 lab capabilities` 读取对应 JSON. [波形仪器](LAB.md#示波器和逻辑分析仪)介绍触发和协议解码.

## 接线与电平

打开 `/bench.html#pins`. 顶部可按 ADC、DAC、PWM、输入捕获、TTL、I²C/SPI 从机、同组逻辑、IRQ、GPIO 和电源筛选. 还能限定 PORT 和高阻输入. 高亮会同时出现在原板图和放大针脚表. 例如选 PWM 后搜 GPT2, 可以比较 GTIOC2A 和 GTIOC2B 的候选位置. 多个关键词用空格分隔取交集, 网页搜 P004,P005 可同时标两根线. 引脚高阻只描述当前 GPIO 方式, 仍需留意共享外设冲突.

板图和放大图使用同一套电平与占用色标. 绿色为高、灰蓝为低、蓝色为外设占用、红色为脉冲, 固定接线按图例区分电源、地和 MD. 方框标出筛选结果, 圆环标出当前选择. 悬停或点击可查看针号、端口、模式与电平. 默认每秒读取一次, 可在图下关闭. 短脉冲和快速变化请用逻辑分析仪.

[![J10-13 置高, J10-15 回读高电平](images/pins.png)](images/pins.png)

用 `toolkit/bin/ra2l1 gpio find "SCI0 RX"` 或向 `/api/gpio/find` POST `{"Resource":"PWM GPT2"}` 做相同的关键词反查. Resources 列工具对应的资源, Functions 是手册信号名. `/bench.html?resource=PWM&pin=P103#pins` 在候选中定位 P103, `/bench.html?pins=P004,P005#pins` 定位当前接线. [逻辑长记录](LAB.md#低速逻辑长记录)使用同一端口组.

元件面朝上, USB 在左. 点击板图上的排针, 再在放大的针脚表上选脚. 搜索 `P407`、`J11-3`、`TXD`、`SCL`、`AN0` 等可以跨接口查找. 复用信号列出芯片的可选功能, 点选引脚只看状态, 不会改变接线或启动外设.

| 接口 | 从左往右 | 位置 |
| --- | --- | --- |
| J10 | 上排 2、4 到 50, 下排 1、3 到 49 | 板子下边缘, 左下角为 1 |
| J9 · PMOD1 | 上排 7 到 12, 下排 1 到 6 | 左上角, 1 脚靠板内侧 |
| J11 · PMOD2 | 上排 7 到 12, 下排 1 到 6 | 485 端子和 WiFi 之间 |
| U11 | 6 到 1 | J10 右段上方, P408、P409 有板载 2.2 kΩ 上拉 |

按野火《瑞萨启明2L1开发板 尺寸图 20221116》、原理图第 9 页和 RA2L1 硬件手册第 17 章、附录 A1.1 排布. 一共 80 个位置, 包含固定接线. 5V、3V3、GND、MD 不接受 GPIO 操作, P200 只读. 接线使用 3.3 V 逻辑, 两个输出不要直接短接.

下面的回环示例需要短接 J10-13 和 J10-15, 并释放其它输出. 如果只查引脚和电平, 执行第一行即可.

```sh
toolkit/bin/ra2l1 gpio list
toolkit/bin/ra2l1 gpio set J10-15 input
toolkit/bin/ra2l1 gpio set J10-13 high
toolkit/bin/ra2l1 gpio get P003
toolkit/bin/ra2l1 gpio pulse P407 low 100
sleep 0.2
toolkit/bin/ra2l1 gpio set P407 input
```

GPIO 可选输入释放 `input` 或 `release`、内部上拉 `pullup`、推挽 `low` / `high`、开漏 `od-low` / `od-release`. 开漏释放时由外部上拉或对端上拉提供高电平. 推挽和开漏都可发单次脉冲, 宽度 1 到 65535 ms, 板上按 1 ms 系统节拍恢复原模式, 同一时间一路. 脉冲期间可以操作其它空闲脚. 网页每秒读取用于看慢变化, 短脉冲请用流程立即读回或接示波器.

## 多路监视与记录

1. 启动需要的通道. 同时使用 CAN、三路串口和 Flash 时, 先停止 CAN, 再选 128 帧实时队列启动, 例如 `toolkit/bin/ra2l1 can start -rate 500 -depth 128`. 参见[内存用量](MEMORY.md).
2. 打开 `/bench.html#live`, 选择运行中的 CAN、485 或 TTL, 点「开始读取」. 只看一路时另一个窗口选「不显示」. 每个窗口保留最近 300 条. 同一实时队列只留一个读取端, 避免和其它页面或脚本分走数据.
3. 点「开启全部记录」让 Flash 同时记录 CAN、485、所有 TTL 和 GPIO 操作. 也可以在记录页自选来源. 通道不在窗口内、停止读取或关闭网页, 都不影响板上周期发送和记录. 需要导出时先点「停止并写入」.
4. 实时队列满了仍会尝试写 Flash. 串口 Lost 或 CAN LiveLost 反映实时队列, 记录页 Dropped 反映存档队列. 还要看控制器 Errors、Overrun 或 Overflow, 硬件没收到的数据无法补录. 连续高速流受分包、轮询和 Flash 擦写耗时限制.

## 独立记录

打开 `/bench.html#log`. [ADC 定速存档](LAB.md#adc-写入-w25q32)、[低速逻辑长记录](LAB.md#低速逻辑长记录)和总线事件记录共享空间, 每次选择一种写入方式. W25Q32 前 3.75 MiB 分成 7680 个 512 B 块, 末尾 256 KiB 只给升级暂存. 勾选记录源不会启动外设. 开始后可以关闭网页或拔掉主机数据线, 板子需要持续供电. 停止时写完剩余数据, 下次从空白块追加. 写满、写入故障和复位后都停止, 不自动覆盖旧记录.

```sh
toolkit/bin/ra2l1 log start -sources can,rs485,ttl,gpio
toolkit/bin/ra2l1 log status
toolkit/bin/ra2l1 log stop
toolkit/bin/ra2l1 log read > trace.jsonl
toolkit/bin/ra2l1 -tcp auto log read -block 0 -count 1
```

- CAN 记录过滤后收到的帧和完成的发送. 串口记录发送与分包接收. GPIO 记录设置和脉冲指令, 不持续采集电平. 实时队列和记录队列独立, 读取网页或 CLI 实时记录不会从 Flash 中移除数据.
- JSONL 每行一个事件. Number 从 1 起, Block 从 0 起. Session 为本次开始时的块号加 1. MS 为板端事件入队时的开机毫秒数, 复位后从头计. CAN 的 Micros 为该次 CAN 启动后的总线时间. TTL 的 ID 标出对应方向的排针.
- 启动总线记录占 2560 B, 包含 2048 B 队列和 512 B 待写块. 一块容纳 492 B 事件. 放不下下一条、等待约 250 ms 或正常停止时提交, 再读回核对. 导出只读已提交块, 若要包含尾部请先停止. 意外掉电可能丢掉待写事件.
- 擦扇区和写 Flash 有延迟. 连续大流量时同时看记录的 Dropped、PendingBytes 和外设各自的丢包/溢出计数. Dropped 在每次启动记录时清零, 复位后也不保留. 发现未知格式或尾块损坏时, 先导出有效块再清空.
- 清空用 `toolkit/bin/ra2l1 log clear -yes` 或网页的确认按钮. 采用逻辑清空, 先擦首扇区, 其余扇区在追加到边界前按需擦除. 记录期间拒绝清空.

## 配置、运行快照和文件

AT24C02 保存配置和计数, Data Flash 保存[规则](AUTOMATION.md#板端规则)和运行快照, ESP8266 用户区可以存文件. 先查询当前状态. 下面的命令不会清空配置或记录.

```sh
r=toolkit/bin/ra2l1
$r lab profile
$r lab runtime
$r lab history
$r lab fileSystem
```

- `/#profile` 的 EEPROM 为两份带版本号和 CRC 的 128 B 配置, 保存当前选中的活动通道和灯. 上电读取最新有效配置, 只恢复选中的灯. CAN、485、TTL 保持关闭, 不分配收发队列. 点「立即加载」或调用 `restore` 才启动保存的通道, 已有冲突端口会拒绝. 不恢复发送任务、回显、从站、GPIO 输出、蜂鸣和 DAC. `clear` 提交空配置, 当前设备继续运行.
- EEPROM 同时保留启动次数和自动快照周期, 只写有变化的 8 B 页. 清空保存的配置不清这两项. `historyInterval` 的 Minutes 取 1 到 1440, 0 关闭定时保存. 在新固件第一次启动时开始计次.
- Data Flash 5 到 7 号块循环写 HST1 快照, 每条 64 B, 共 48 条, 写满时每次淘汰最早的 16 条. `runtime` 读实时值, `checkpoint` 手动记一条, `history` 按新到旧列出, `historyClear` 只擦快照. 定时快照遇到 ADC 采集或 W25Q32 记录会推迟, 手动写入会返回忙. 快照含本次启动序号、开机毫秒数、堆空闲和最低值、CAN 帧数、485 和 TTL 字节数、丢失计数. 通道重新启动后分别计数, TTL 合计当前打开的端口.
- `/#files` 在上位机实现 EFS1 文件系统. ESP-AT 用户区 3 MiB 的前两个 4 KiB 扇区轮换保存带序号和校验的目录. 文件可用 3064 KiB, 动态分配, 占用空间向上取整到 4 KiB. `fileSystem` 返回文件列表、容量、可用空间和目录剩余字节. `fileList` 只返回列表.
- Name 用相对路径, 最长 200 个 UTF-8 字节, 用 / 区分目录前缀. `fileSave` 传 Base64 的 Content, 指定 Overwrite 为 true 才可覆盖, 需要足够空间先写完整副本. 大文件可用 `ra2l1 lab fileSave -` 从标准输入读 JSON. 数据逐页回读, 最后提交目录. `fileLoad` 校验 CRC, `fileRename` 改路径, `fileDelete` 释放空间. 加载文件不会自动执行. 不要同时从多台主机写文件或直接改 user_data. 旧格式有文件时请用旧工具导出后再迁移.

以下是单独操作的例子. `save` 会替换已保存的配置, `checkpoint` 写入一条快照. 文件名按你的目录修改.

```sh
$r lab save '{"Keep":["can","rs485","ttl","led"]}'
$r lab profile
$r lab runtime
$r lab checkpoint
$r lab history
$r lab historyInterval '{"Minutes":0}'
$r lab fileSystem
$r lab fileSave '{"Name":"bench/example.txt","Content":"SGVsbG8="}'
$r lab fileRename '{"Name":"bench/example.txt","NewName":"notes/demo.txt"}'
$r lab fileLoad '{"Name":"notes/demo.txt"}'
$r lab fileDelete '{"Name":"notes/demo.txt"}'
```
