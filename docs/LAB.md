# 信号与仪器

[返回首页](../README.md) · [引脚图](WORKBENCH.md#接线与电平) · [内存预算](MEMORY.md) · [自动化](AUTOMATION.md) · [采集协议](PROTOCOL.md#仪器和规则)

打开[工作台](SETUP.md)根路径查看板端状态. 用顶部的通信、信号、自动化、存储分组进入工具. 串口控制通道 SCI1 和 WiFi 模组 SCI2 保留. U11 不装 OLED 时按普通排针使用. [TTL 接线](BUSES.md#ttl-串口)列出复用关系. 有输出冲突时, 先停掉使用该脚的功能, 再把普通 GPIO 设回 input.

网页、CLI 和 AI 使用同一套操作名和 JSON. 下面的命令在项目根目录运行, 构建方式见[安装指南](SETUP.md). CLI 可在子命令前加 `-tcp auto` 或 `-tcp 板端IP`. HTTP 的 `X-RA-Link` 选 uart 或 tcp. 流程中的 Op 加 `lab.` 前缀, 例如 `{"Op":"lab.board","Args":{"BeepMS":80}}`. 文件操作、清除快照和清除 EEPROM 配置单独调用.

```sh
r=toolkit/bin/ra2l1
$r lab board
$r lab board '{"LED":4,"BeepMS":80}'
$r lab temperature
$r lab adc '{"Pins":["P003","P008"],"ReferenceMV":3300}'
curl -fsS -H 'X-RA-Link: uart' -d '{"Pin":"P003","Samples":500,"Hz":5000}' \
  http://127.0.0.1:28788/api/lab/adcCapture
```

## 外部信号怎么接

在 `/#analog` 选择信号输入, 点「在接线图中定位」可直接打开对应排针. 元件面朝上, USB 在左. 外部信号与板子共地, 电压限制在 GND 到本板 AVCC 之间. 参考电压只影响数值换算. 外部输出接入前, 先断开同脚的输出或回环线.

| 接线位置 | 信号 | 共地 |
| --- | --- | --- |
| J10 下排左起第 8 脚, J10-15 | P003 · AN003 | J10-11 或 J10-12 |
| J10 上排左起第 8 脚, J10-16 | P008 · AN014 | J10-11 或 J10-12 |
| J10-27、32、36、37、38、39 | P011、P010、P013、P012、P015、P014 | J10-21 到 24 |
| PMOD1 上排左起第 1 到 4 脚, J9-7 到 10 | P004、P005、P006、P007 | J9-5 或 J9-11 |
| U11 从右起第 5、6 脚 | P503、P504 | U11-2 |

短接 J10-13 和 J10-15 后可用 P407 驱动 P003 测试, 此时外部信号可接 J10-16. P014 与 DAC 共用, 开 DAC 时能内部回读这只脚. P000 是板载电位器.

- `board` 读取 Keys、LED、LEDRead、BeepMS、BeepHold、Buzzer 和 DAC. LED 的位 0 到 2 对应红、蓝、绿, Keys 的位 0 到 1 对应 KEY1、KEY2. BeepMS 为 0 到 65534, 0 立即停止, 到点由板子关断. `{"BeepHold":true}` 开启持续鸣响, 与 BeepMS 二选一. 持续时回读 BeepHold=true、BeepMS=0, Buzzer 是实际输出电平. 省略的字段保持原值.
- `temperature` 取片内温度和内部参考各 16 次均值. 结温按硬件手册 32.3.1 的 CAL125 和典型斜率 -3.3 mV/°C 估算. EstimatedVCCMV 按内部参考典型 1.48 V 估算. 两项均会受器件偏差影响, 结温只反映本芯片. 参数见[瑞萨 RA2L1 数据手册](https://www.renesas.com/en/document/dst/ra2l1-group-datasheet).
- `adc` 支持 Pin 或 Pins, 一次选择最多 16 路, 丢弃首轮扫描, 第二轮按请求顺序读回. 慢速趋势在 `/#trendADC`, 保留最近 90 组, 间隔受主机轮询影响. `ReferenceMV` 默认 3300, 可填实测 AVCC. 电压按原始码乘参考电压再除以 4096 换算.
- `adcCapture` 在 `/#analog` 由 GPT6 经 ELC 触发 1 到 4 路扫描, DTC 链逐路搬运. 硬件按通道号顺序转换, 同组内有采样时间差. 每路至少 100 Hz 和 2 点, 合计每秒最多 100000 点, 一次最多 2048 点. 单路沿用 Pin 和 Codes, 多路用 Pins 数组, 返回 Channels 中各路的 Codes、实际 Hz 和最小、最大、平均毫伏数. 与逻辑采集共享 GPT6. 定速采集会独占 ADC, 和 ADC 阈值触发规则互斥.

## 示波器和逻辑分析仪

板载 DAC 在 P014 输出 250 Hz 正弦波, ADC 以 64 kS/s 从同一引脚采集 1024 点. [复现这次采集](TESTING.md#单板自检)无需外接信号源.

[![P014 上的 250 Hz 信号与示波器自动测量结果](images/scope.png)](images/scope.png)

- 示波器在 `/studio.html`. 先看通道下拉框的排针号和引脚名. 上下两格分别选接线和量程, 量程旁是中心电压 mV. 左轴跟随第一路, 每路可单独调节. 参考电压用来换算显示值和触发阈值.
- 逻辑分析仪在 `/studio.html?mode=logic`. 选 PORT 后依次添加引脚. 同组各位共用一次 PIDR 采样. 支持读取已经配置成输出的脚. 可以按电平和脉宽筛选完整脉冲, 点结果定位两端, 也能导出 VCD.
- 单次抓一帧后保持. 运行逐帧抓取, 回读期间有间隔, 切到后台不再开始下一帧. 停止会取消当前请求并释放票据, 上一个完整画面仍在. 自动设置先自由抓一次, 按各路幅度调量程, 能测出首路频率时尽量显示四个周期.
- 调每格时间可以裁剪当前帧. 勾选自动采样率后, 下一次按每路点数和十格时间选采样率, 不超过硬件上限. 滚轮按指针位置缩放, 拖动平移或移动游标. 双游标读数取最近的真实采样点. 时域有触发时以触发点为零, CSV 和 VCD 从首样本起算.
- 余辉最多保留前七帧, 参考波形画虚线. 修改通道、实际采样率、参考电压或点数会清掉旧波形. 周期统计至少需要两个上升沿. 模拟阈值取峰峰范围的 45% 和 55% 做迟滞, 低于 8 个码的起伏不估频. 有效值包含直流分量.
- 满 8 点可查看频谱. 主机先减均值、加 Hann 窗, 再补零到 2 的幂, 返回线性单边峰值 mV 和频点间隔. 频谱峰值是最高谱线的频率. 补零不会提高分辨相邻信号的能力.

板上用 GPT6 定时、DTC 搬运, 模拟和数字共用一个采集器. 单次采集每路最少 2 点、100 S/s. ADC 总计最多 2048 点、100 kS/s, 支持 1 到 4 路扫描, 同组内转换依次发生. 数字每路最多 2048 点, 自由采集最高 200 kS/s. 触发采集要在中断里重装下一块, 数字也限到 100 kS/s. 需要长时间连续记录时用下文的 ADC 写入 W25Q32.

```sh
r=toolkit/bin/ra2l1
$r lab capabilities
$r lab resources
$r lab adcCapture '{"Pin":"P014","Hz":32000,"Samples":1024,"Analyze":true,"Trigger":"rising","Threshold":2048,"PreTrigger":256,"TimeoutMS":800}'
$r lab scope '{"Pins":["P004","P005"],"Hz":100000,"Samples":2048,"Trigger":"match","Levels":"10","PreTrigger":512,"VCD":true}'
$r lab scope '{"Pins":["P100"],"Hz":96000,"Samples":1024,"Decode":"uart","Baud":9600}'
```

HTTP POST 路径为 `/api/lab/操作名`. `capabilities` 汇总排针、堆、定时器、中断、采样限制和常用命令, 分几次查询, 不保证同一时刻. `resources` 只读板端资源. 例如 `{"Op":"lab.resources","Expect":{"Capture":false},"TimeoutMS":2000}` 可以等采集器空闲. `TriggeredCaptureActive` 表示触发抓取还在进行, 包括采满触发后数据的时间.

| JSON 参数 | 用法 |
| --- | --- |
| Trigger | 省略为自由采集, 上升沿 rising、下降沿 falling、高 high、低 low. ADC 高为大于等于 Threshold, 低为小于 Threshold. 数字额外支持 match. 同步输出 Drive 时只允许自由采集 |
| TriggerPin、Threshold | 默认第一路. ADC 阈值是 0 到 4095 的码值. 网页以 mV 输入后换算. 多路 ADC 按 Pins 顺序返回 Channels |
| Levels | match 按 Pins 顺序写 0、1 或 X, X 跳过该位, 至少选择一位. 按当前电平匹配, 无需先出现边沿 |
| PreTrigger、TimeoutMS | PreTrigger 是触发前保留的每路点数, 小于 Samples. 攒够这些点以后等待 1 到 10000 ms, 默认 1000 ms. TriggerIndex 从 0 开始, 值等于 PreTrigger |
| Analyze | ADC 传 true 时增加 Measurements 和 Spectrum. StepHz 是每格谱线的频差, PeakHz 为主峰频率 |
| Decode、Baud、UARTFormat、Mode | [协议解码](#协议解码)结果在 Decoded.Symbols. Start、End 是窗口内从 0 开始的样本序号, 含两端. Text 是读数, Error 标记错误. 采样率不足等提示见 Decoded.Warning |
| VCD | 传 true 时数字结果增加 VCD 文本, 时间单位 ns. 两种仪器的网页都能导出时域 CSV |

### 协议解码

在逻辑分析仪右侧选「协议解码」. C1、C2 按采集时添加引脚的顺序分配, 信号用 3.3 V 逻辑并共地. 波形顶部按时间标出数据, 红色表示错误. 点「协议与脉冲」里的结果会放大对应区间并定位两个游标. 保持波形后换协议、波特率、串口格式或 SPI 模式, 可以直接重解码当前窗口. 「套用」将下次采集设为按钮上的采样率和 2048 点, 关闭按时基自动选采样率并恢复全幅, 保留触发设置.

| 协议和 Decode | 接线和参数 | 采集建议与读数 |
| --- | --- | --- |
| UART `uart` | C1 接 RX, 默认 8N1 | 9600 baud 可用 76.8 kS/s. 每字节显示 HEX, 检查校验位和停止位 |
| [Modbus RTU](https://www.modbus.org/file/secure/modbusoverseriallegacy.pdf#page=13) `modbus` | C1 接收发器逻辑侧 RX, 不可直接接 RS-485 A/B | 串口设置同 UART. 按空闲间隔分帧, 显示十进制站号、十六进制功能码和数据或异常码, 检查 CRC. 截在窗口两端的报文可能报 CRC 错 |
| I²C `i2c` | C1 SCL, C2 SDA | 慢速时钟, 7 位地址、读写方向、ACK/NACK |
| SPI `spi` | C1 SCK, C2 MOSI, 可选 C3 MISO 和 C4 低有效 CS | 慢速时钟, Mode 为 0 到 3, 8 位 MSB 优先 |
| [PS/2](https://digilent.com/reference/_media/pmod%3Apmod%3ApmodPS2_rm.pdf#page=3) `ps2` | C1 CLK, C2 DATA, 5 V 设备先转换电平 | 建议 100 kS/s, 最低 80 kS/s. 读键鼠发往主机的字节, 检查奇校验和停止位 |
| [NEC 红外](https://docs.mosiwi.com/en/latest/various_resources/nec/nec.html) `nec` | C1 接红外接收头的低有效解调输出 | 建议 16 kS/s、2048 点、下降沿触发、预触发 25%. 标准帧约 68 ms, 提高采样率会缩短窗口. 支持扩展地址、命令反码检查和重复码. 长记录选 5 kS/s |
| DHT11 `dht11`、[DHT22](https://www.makerguides.com/wp-content/uploads/2019/02/DHT22-AM2302-Datasheet.pdf#page=6) `dht22` | C1 接 DATA, 按型号选择, 由外部主机发起读取 | 建议 100 kS/s, 最低 80 kS/s. 上升沿触发抓主机释放总线后的响应, 校验 40 位数据, 显示湿度和温度 |

UART 和 Modbus 的 `UARTFormat` 可选 `8N1`、`8N2`、`8E1`、`8O1`. `Baud` 为 0 时按最短完整脉冲估计, 缺单比特脉冲时请手填. 每位至少采 4 点, 建议 8 点. 日常 115200 串口请使用 TTL 工具直接接收. 解码只处理已抓到的一帧, 不跨传输间隔拼接.

```sh
r=toolkit/bin/ra2l1
$r lab scope '{"Pins":["P100"],"Hz":76800,"Samples":2048,"Decode":"modbus","Baud":9600,"UARTFormat":"8E1"}'
$r lab scope '{"Pins":["P100"],"Hz":16000,"Samples":2048,"Decode":"nec","Trigger":"falling","PreTrigger":512,"TimeoutMS":3000}'
```

`lab decode` 或 `POST /api/lab/decode` 只在主机上重解码. 传入实际 `Hz`、`Decode` 和按通道顺序排列的 `Bits` 字符串数组, 其余解码参数同 `scope`. 取前 1 到 4 路, 每路 1 到 16384 点, 等长且只含 0 和 1. 直接返回解码对象, 读结果用 `Symbols`.

## 低速逻辑长记录

在 `/studio.html?mode=logic&flash=1` 选择 PORT 和采样脚. “查看接线”高亮当前配置, “回读接线”高亮波形所属的引脚. 例如选择 PORT0 的 P004、P005, 对应 J9-7、J9-8. 只读取 PIDR, 不改原有输入输出配置. 允许旁观自己输出的数字信号.

- 每组只读一次端口, 1 到 5000 S/s. 长记录和实时逻辑采集、ADC 定时采集共用 GPT6 和 DTC. 记录时不能再开另一种 Flash 记录、SPI 从机或擦除记录区. CAN 和 485 仍能收发.
- 记录长度填 0 写到剩余空间耗尽, 也可以填秒、分钟、小时或每路点数. 关闭浏览器不会停止. “停止并保存”把当前未满的块写完, `log stop` 也能正常收尾. 触发、同步逐位输出请用短帧采集. 低于一个采样周期的脉冲可能漏掉.
- 每个 512 B 块留 464 B 位流, 每时刻按选择顺序存各脚的一位. 单块最多存 `floor(3712 / 通道数)` 组. 把目标写入间隔设为 N 秒时, 单块再限制到 N × Hz 组. 选择“按容量装满一块”可获得最长时间. 页面默认目标 60 秒. 板端按 DTC 段处理, 提交时间还会受一段采样时间和 Flash 擦写影响.
- 已采包含当前 DTC 段, 已保存只统计写入并回读校验通过的块. 断电丢失未提交部分, 复位后可从列表查已保存的会话. 记录区顺序追加, 写满停止, 不覆盖旧会话. 状态 Error 5 表示写入追不上, 4 表示 I/O 错误.
- 选记录后按秒定位或拖动滑块, 点击读入波形. 一次最多读 16384 组, 可以跨块, 不会拼接下一个会话. 读入窗口可用协议解码、测量和脉冲搜索. CSV 和横轴从会话开始计时, VCD 从本窗口首点计时. 要导出整段, 使用下面的 JSONL 命令.

空盘 7680 块、按容量写满时的理论时长如下. 每路都按表中采样率工作.

| 通道数 | 采样率 | 每块组数 | 预计时长 |
| ---: | ---: | ---: | ---: |
| 1 | 10 Hz | 3712 | 33 天 |
| 2 | 100 Hz | 1856 | 39.6 小时 |
| 4 | 1000 Hz | 928 | 118.8 分钟 |
| 8 | 5000 Hz | 464 | 11.9 分钟 |

```sh
r=toolkit/bin/ra2l1
$r lab logicRecord '{"Pins":["P004","P005"],"Hz":100,"Points":60000,"FlushSeconds":60}'
$r lab logicStatus
$r lab logicStop
$r lab logicList
# 以下假设列表里 Session 为 1, Blocks 为 33. 换成实际会话和块数.
$r lab logicRead '{"Session":1,"Start":1000,"Samples":4096,"VCD":true}'
$r log read -block 0 -count 33 > logic.jsonl
```

`logicList` 从新到旧每页最多跨 32 个会话, 要继续时把非零的 Before 传回. 指定 Session 可直接查一段记录. Session 等于首块编号加 1. `logicRead` 的 Start 是从零开始的样本序号, Samples 默认 4096. 解码参数同 scope. 每个导出块的 Logic 中有 Hz、Offset、Samples、Pins 和同序的 Bits 字符串数组. 第 i 个样本的时间为 (Offset + i) / Hz 秒. 读取时间取决于块数, 大批量导出优先选串口.

## ADC 写入 W25Q32

```sh
$r lab adcCapture '{"Pins":["P004","P005"],"Hz":50000,"Samples":1024}'
$r lab adcRecord '{"Pins":["P004","P005"],"Hz":2000,"Points":3001}'
$r lab adcStatus
$r lab adcStop
$r log status
$r log read -block 0 -count 1
```

Hz、Samples、Points 均按每一路填写. 表里按所有通道合计计算采样率和 RAM 点数.

| 模式 | 总采样率 | 点数与策略 |
| --- | --- | --- |
| 持续写入 | 1 到 5000 点/秒 | Points 为 0 写到满, 或指定至少 2 点. 4 块缓冲轮换, 可断开主机 |
| 短波形写入 | 大于 5000 到 100000 点/秒 | 每路至少 2 点, 合计至多 2048 点. 先抓整段, 再分块落盘 |

- 记录区共享[总线日志](WORKBENCH.md)的前 3.75 MiB, 追加写入, 启动 ADC 记录前须先停止总线记录. CAN 或串口仍可按[内存余量](MEMORY.md)运行. 不触碰升级暂存区. `adcStop` 或 `log stop` 会提交尾块. 断电可能丢失尚未提交的样本.
- 单路每 512 B 含 236 点, 每段向上取整到完整块. 空盘 7680 块, 最多 1812480 点. 5000 点/秒约需 10.59 KiB/s, 可录约 362.5 秒. 1000 点/秒约 30 分 12 秒. 100000 点/秒抓 2048 点历时 20.48 ms, 写 9 块共 4608 B. 这些时长只算采样, 不包含末尾写入和网络导出.
- 两路、三路、四路每块分别放 117、78、58 组, 每组包含每路的一个样本. 例如双路各 2000 Hz, 3001 组需 26 块, 用时约 1.50 秒, 写 13 KiB. 网页按实际剩余块数和可用堆估算能否开始.
- `adcStatus` 的 Received 按完成的 DTC 批次更新, Saved 为已提交的点数, Error 5 表示缓冲追满, 4 表示硬件访问错误. 缓冲满时停采, 保留未覆盖的数据. 记录时尽量避免大文件传输或耗时操作. 通用状态的 Records 按块内事件计, ADC 每块一条事件.
- `/#analog` 选任意 ADC 块号, 可看该块波形或导出整个会话 CSV. 第一个块号为 Session 减 1. JSONL 单路的 ADC 或多路的 Channels 各项里有 Pin、Hz、Offset、ReferenceMV 和 Codes. 第 i 点相对秒数为 (Offset + i) / Hz. 记录头 MS 为装块时间.

## 输出和总线

```sh
$r lab dac '{"Code":2048}'
$r lab adc '{"Pin":"P014"}'
$r lab dacOff
$r lab wave '{"Hz":4000,"Values":[1000,1700,2000,3000]}'
$r lab waveStatus
$r lab waveStop
$r lab scan
$r lab i2c '{"Address":50,"Data":"00","Read":8}'
$r lab spi '{"Clock":"P102","CS":"P103","MOSI":"P101","MISO":"P100","Mode":0,"HalfUS":12,"Data":"AA5500"}'
$r lab pwm '{"Pin":"P101","Hz":1000,"Duty":250}'
$r lab scope '{"Pins":["P100"],"Hz":100000,"Samples":512}'
$r lab pwmOff '{"Pin":"P101"}'
$r lab pwmGroup '{"Outputs":[{"Pin":"P101","Hz":1000,"Duty":250},{"Pin":"P100","Hz":1000,"Duty":400},{"Pin":"P102","Hz":500,"Duty":500},{"Pin":"P103","Hz":500,"Duty":750}]}'
$r lab pwmGroup '{"Outputs":[{"Pin":"P101","Stop":true},{"Pin":"P100","Stop":true},{"Pin":"P102","Stop":true},{"Pin":"P103","Stop":true}]}'
$r lab scope '{"Pins":["P100"],"Hz":100000,"Drive":"P101","Pattern":"01001101"}'
```

- `/#dac` 的 DAC 在 P014, 固定输出码 0 到 4095. GPT9 和 DTC 循环播放 2 到 256 点, Hz 指每秒更新的点数, 周期频率为 Hz 除以点数. 最大每秒更新 20000 点. 关闭网页后继续输出, 直到停止或复位.
- `/#i2c` 默认使用 U11-3 P408 和 U11-4 P409, 与 SCI3 互斥. 板载 EEPROM 留给配置服务. 可以指定 SCL 和 SDA 换到其它空闲排针, 外接总线需要上拉. 7 位地址用十进制, 读写各最多 128 B, 先写后读使用重复起始. 网页地址用十六进制, 示例中的十进制 50 对应 0x32.
- `/#spi` 低速软件主机按 MSB 优先交换 1 到 256 B, CS 可省略, Mode 为 0 到 3, HalfUS 是每半周期额外延时 1 到 40 µs. 软件 SPI、I²C 受中断和调度影响.
- `/#pwm` 可选 GPT1、2、4、5、7、8, 每个定时器有 A/B 两路, 同一计数器共用周期, 占空比各自设置. 同一输出只能选一个复用脚. `pwmGroup` 一次提交 1 到 12 个输出, 整组校验后用 GTSTR 同步启动涉及的计数器. 改动 A 或 B 会重启这只计数器, 改共享频率请把两路一起提交. Duty 用千分比, 1 到 999. Hz 为 1 到 1000000, 返回取整后的实际配置. `pwmList` 查询运行列表.
- `/#scope` 用 DTC 一次读取同一 PORT 的 PIDR, 各位共享采样时刻, 每秒 100 到 200000 点, 总长 2 到 2048 点. 可选 Drive 同步输出 1 到 2047 位, 首样本是首位输出前的电平. 网页按完整上升沿周期估计频率、占空比和高电平宽度, 分辨率由采样间隔决定.

## I²C 和 SPI 从机

从机在 RA 上直接应答, 电脑负责生成模板、编辑寄存器和解析结果. 两者都走 PMOD2, 与占用相同引脚的 TTL、GPIO、PWM 等互斥. 停用后释放引脚和 RAM. 外部主机与 RA 共地, 使用 3.3 V 电平.

| 端子 | I²C 从机 IIC1 | SPI 从机 SPI0 |
| --- | --- | --- |
| J11-1 P103 | 空闲 | CS, 低有效 |
| J11-2 P101 | SDA | MOSI, 输入 |
| J11-3 P100 | SCL | MISO, 输出 |
| J11-4 P102 | 空闲 | SCK |
| J11-5 | GND | GND |

`/#i2cSlave` 使用 7 位地址, SDA 和 SCL 要有上拉. `Address` 默认取模板值, JSON 自定义用十进制 8 到 119. `Offset` 也是十进制, `Data` 用 HEX. 网页地址和偏移均为 HEX. 建议先启动, 在对端执行读写, 再查状态和映像.

```sh
$r lab i2cSlave '{"Device":"register","Address":50,"Offset":16,"Data":"AA BB CC DD"}'
$r lab i2cSlaveStatus
$r lab regRead
$r lab regWrite '{"Offset":18,"Data":"11 22"}'
$r lab i2cSlaveStop
$r lab i2cSlave '{"Device":"mpu6050","Axes":[-100,123,16384]}'
$r lab i2cSlaveStop
```

| Device | 默认地址 | 模拟范围 |
| --- | --- | --- |
| register | 0x32 | 首字节为指针, 连续读写自动递增, 支持重复起始和续读 |
| [pcf8574](https://www.nxp.com/docs/en/data-sheet/PCF8574_PCF8574A.pdf) | 0x20 | 直接读写偏移 0 的单字节锁存值, 初值 FF |
| [lm75](https://www.ti.com/lit/ds/symlink/lm75a.pdf) | 0x48 | 指针 0 到 3 映射到 00、02、04、06, 每项两字节. Celsius 默认 25, 范围 -55 到 125, 温度按 0.5 °C 编码, 总线只读 |
| [mpu6050](https://hw101.tbs1.de/mpu6050/doc/MPU-6000-6050-Register-Map.pdf) | 0x68 | 75 返回 68, 6B 初值 40, 3B 开始存放 Axes 三个有符号 16 位原始码, 大端. 总线不能改写 75 和 3B 到 48 |
| at24c02 | 0x50 | RAM 初值 FF, 写入在 8 B 页内回绕, 可跨页读. 与板载配置 EEPROM 独立 |

模拟范围只覆盖表中寄存器行为, 无实体传感器的动态采样、引脚中断或 EEPROM 写忙周期. `ReadOnly:true` 禁止总线修改数据, 仍可选指针和用 `regWrite` 更新任意位置. `regRead` 取全部 256 B, 停止后映像丢弃.

`/#spiSlave` 按 MSB 优先收发 8 位数据. 开启前外部主机保持 CS 高. 模式 0、2 每传一个字节须拉高 CS 再重新选中, 模式 1、3 可连续传输. 回复 1 到 128 B 循环, 跨片选延续下标. 查询返回接收总量、最近 128 B、下一回复偏移和错误标志. 从低速开始, DTC 在发送缓冲腾空时自动装载回复, 接收逐字节进中断, 需给接收留足时间. 使用前停止总线和 ADC 写入, 释放 SPI0 后再访问 W25Q32 和升级.

```sh
$r lab spiSlave '{"Mode":1,"Data":"A5 65 83 21"}'
$r lab spiSlaveStatus
$r lab spiSlaveStop
```

## 数字时序和输入捕获

`/#pattern` 用 GPT3 + DTC 一次写同一 PORT 的置位、复位掩码. 每段 Levels 从左向右对应 Pins 的给定顺序, Ticks 是保持步数. 电脑把各段展开, 设备只播放已编译的序列. 每秒 1 到 200000 步, 实际步频受定时器取整影响. 循环最多 256 步, 单次最多 1000 步. 单次播完 Running 为 false, Ticks 非零时仍保持末态并占用引脚. 显式 patternStop 恢复输入. 可同时用 GPT6 的 scope 回读.

```sh
$r lab pattern '{"Pins":["P100","P101","P102","P103"],"Hz":4000,"Loop":true,"Segments":[{"Levels":"1111","Ticks":1},{"Levels":"0110","Ticks":1},{"Levels":"0100","Ticks":1},{"Levels":"0000","Ticks":1}]}'
$r lab patternStatus
$r lab patternStop
$r lab meter '{"Pin":"P103","Samples":32,"Divider":1}'
$r lab meterStatus
$r lab meterStop
```

`/#meter` 可选与 PWM 相同的 GPT1、2、4、5、7、8 引脚. 独占所选计数器 A 和 B, 上升沿锁存周期并清零, 下降沿锁存高电平拍数. 时钟 48 MHz, Divider 可选 1、4、16、64、256、1024. GPT1、2 为 32 位, 其余为 16 位, 如 16 位不分频周期应小于 1.365 ms. 慢信号增大分频, 过短脉冲、计数溢出或边沿过快可能报错或漏测. 无边沿时持续等待, 可主动停止.

每次请求 1 到 1024 周期, 记录全部周期的最小和最大拍数. Captures 最多保留前 24 对周期和高电平拍数, 主机据此计算频率、占空比、平均周期和高低脉宽. 采够或错误停止计数, 结果保留到 meterStop. 主机流程中可以用 `{"Op":"lab.meterStatus","Expect":{"Running":false,"Error":0},"TimeoutMS":3000}` 等待, 在 Finally 里调用 lab.meterStop.
