# CAN、RS-485 与 TTL

[返回首页](../README.md) · [连接与配网](SETUP.md) · [实时监视和存档](WORKBENCH.md#多路监视与记录) · [帧协议](PROTOCOL.md)

从仓库根目录运行示例. 默认走控制串口, 使用 WiFi 时在子命令前加 `-tcp auto` 或 `-tcp 板端IP`. 上电后各通道默认关闭. 需要收发测试数据时再接对应的总线或回环线.

## CAN

打开 `/can.html`.

1. 接好 J5 的 CANH, CANL 和共地. 两端终端匹配, 选择相同的经典 CAN 速率. 默认 500 kbit/s. 正常模式参与 ACK. 只听模式不发送或应答, 总线上还需其他正常节点提供 ACK.
2. 输入 ID 和数据. 标准 ID 最多三位十六进制, 扩展 ID 最多八位. 数据可用 HEX 或字符串, 字符串按 UTF-8 计算, 经典 CAN 最多 8 字节. 远程帧只填请求 DLC.
3. 可以选择单次发送、周期发送或自动应答. 在快捷区输入名称, 点「保存当前帧」留在本机浏览器. 周期和应答模板一起保存槽号、次数、周期、增量或触发条件. 点击模板名载入编辑, 可更新、取消编辑另存或删除. 任务槽参数完全匹配时显示保存的名字.
4. 快捷区「发送」只发一次. 需要运行任务时先载入, 确认槽号后点「设置周期任务」或「设置应答」. 槽号 1 到 6, 同槽覆盖, 次数 0 持续. 关闭页面不会撤销已下发的任务. 清除槽、停止 CAN、重新启动或板子复位可结束任务. 板子上电等待命令, 从不自行启动 CAN.
5. 快捷帧按浏览器和访问地址分别保存. 「导出」保存为电脑上的 JSON 文件, 「导入」检查整份文件后合并, 跳过完全相同的帧. 文件导入和载入都不会发帧.
6. 打开网页只同步状态. 点「开始读取」消费设备队列, 「暂停刷新」继续收取数据, 「停止读取」让出队列和连接. 网页保留最近 20000 条, 表格展示最后 500 条, CSV 导出全部筛选结果. 同一总线请只留一个读取端.

### CAN 命令

```sh
toolkit/bin/ra2l1 info
toolkit/bin/ra2l1 can start -mode normal -rate 500
toolkit/bin/ra2l1 can reply -slot 2 -trigger 321 322#CAFE1234
toolkit/bin/ra2l1 can send 123#11223344
toolkit/bin/ra2l1 can send 00000321#R8
toolkit/bin/ra2l1 can every -slot 1 -period 100 -step 1 -count 10 18FF0001#00FF
toolkit/bin/ra2l1 can read -duration 2s -json
toolkit/bin/ra2l1 can status
toolkit/bin/ra2l1 can config
toolkit/bin/ra2l1 can cancel -slot 1
toolkit/bin/ra2l1 can stop
```

- 速率用 kbit/s, 周期和超时用 ms. `-timeout 0` 单次尝试, 正值允许硬件重试. `accepted` 表示命令已受理, 确认发送完成看 TX、Failed 和对端记录.
- CLI 用八位 ID 区分扩展帧. 远程帧触发条件如 `-trigger 321#R`. 自动应答按 ID、帧格式和类型匹配. 只听用 `-mode listen`.
- 记录按 `((key ^ accept) & mask) == 0` 筛选, 例如 `-accept 0x321 -mask 0x7ff`. 过滤不影响自动应答. 位 31 标记扩展帧, 位 30 标记远程帧, ID 右对齐.
- CAN 实时队列默认 256 帧, 可用 `can start -rate 500 -depth 128` 改成 128 帧. 深度 64、128、256 对应 1536、3072、6144 字节. 切换深度前先停止 CAN. 同时开三路串口和 Flash 时建议选 128 帧. 停止 CAN 会清空板上未读记录并释放缓冲, 网页的「停止读取」仍会让 CAN 继续工作. 用 [内存查询](MEMORY.md) 查看当前占用.
- `read` 默认持续输出 CSV, Ctrl+C 结束, `-once` 只取一批. LiveLost、Overflow、Missed 分别对应实时队列被覆盖、控制器溢出和错过任务.

板上 TJA1042 接 CAN0, TX 为 P109, RX 为 P110. CAN 由外部 8 MHz 晶振驱动. RX 用邮箱锁存时间, 每位计一次, 500 kbit/s 时每格 2 µs. GPT0 每 1 ms 扩展 16 位时间戳并调度周期任务, AGT 保留. TX 在检测到完成时记时. 启动时重新计时, 两块设备的时间不能直接相减.

低速排查时同时查看发送端的错误计数和接收端的 ECSR. 在两节点测试中, 20 和 25 kbit/s 连发曾出现帧格式错误和缺帧, 当时 Overflow 与 LiveLost 都为 0. 使用低速率前请在目标总线上核对收发计数.

## RS-485

打开 `/rs485.html`. 485 与 J9-2/J9-3 的 [TTL](#ttl-串口) 共用 SCI9, 换用前点停止. SCI0 和 SCI3 的 TTL 可以同时运行, 在 `/bench.html#live` 选一两路监视, 其它通道可以继续记录到 Flash. 485 和 TTL 的快捷帧分开保存. 各页共用[连接设置](SETUP.md). 右上角「网络设置」可自动发现或手动填 IP. 打开页面只同步配置, 选择「开始读取」消费记录. 初次联调两端使用普通收发和相同的波特率、数据位、校验、停止位.

### 自定义快捷帧

1. 在发送区选择 HEX 或字符串. 默认不追加任何字节, 字符串按 UTF-8 编码. 按需启用 CRLF 和 Modbus CRC16. 也可以在收发记录旁点「载入」复用原始字节, 此时自动关闭追加校验以免重复.
2. 检查实际字节预览, 在「自定义快捷帧」输入名称, 点「保存当前帧」. 名称、格式、内容、换行和校验选项一起保存在本机浏览器. 点击名称重新载入, 可以修改、更新或取消编辑再另存. 快捷区的「发送」只发一次.
3. 访问地址或端口不同, 浏览器存储也独立. 点「导出」把 JSON 文件存到电脑, 在另一套工具点「导入」可合并到已有列表. 完全相同的条目跳过, 遇到格式错误整份拒绝. 文件载入不会向总线发送数据.
4. Modbus RTU 是可选组帧器. 需要时再勾选「显示 RTU 校验」. 原始数据不要求有 Modbus 校验. 组帧器生成的帧按 HEX 和自动追加 CRC 保存.

### RS-485 命令

```sh
toolkit/bin/ra2l1 rs485 status
toolkit/bin/ra2l1 rs485 start -baud 115200 -bits 8 -parity N -stop 1
toolkit/bin/ra2l1 rs485 send -text "hello"
toolkit/bin/ra2l1 rs485 send -data "01 03 00 00 00 02" -crc -wait 300ms
toolkit/bin/ra2l1 rs485 every -period 250 -count 5 -data 001122FF
toolkit/bin/ra2l1 rs485 cancel
toolkit/bin/ra2l1 rs485 read -duration 3s -json
toolkit/bin/ra2l1 rs485 start -echo
toolkit/bin/ra2l1 rs485 start -slave 1
toolkit/bin/ra2l1 rs485 status
toolkit/bin/ra2l1 rs485 stop
```

- 监视窗口和 CLI 共用同一接收队列, 看 CLI 前先在网页点「停止读取」. `-wait` 会输出时限内读到的记录, 包括之前未取的记录. 使用 `-duration` 或 Ctrl+C 停止读取.
- 启动 485 时按需申请 1472 字节, 包含驱动上下文和收发缓冲. 停止 485 会清空板上未读记录并释放缓冲. 发送中返回忙时, 等发送完成再停止. 用 [内存查询](MEMORY.md) 查看当前占用.
- 站号 1 到 247. 模拟从站提供 16 个 RAM 保持寄存器, 支持 03、06、10 (十六进制), 非本站和 CRC 错误的帧不应答. 不支持广播和完整的 Modbus 功能集. 重新启动串口会清空寄存器、记录和周期任务.
- 周期任务在板端运行, 只用于普通模式. 次数为 0 会持续运行, 忙时跳过并计数, 取消后允许当前帧发完. 关闭页面不会清除已经下发的参数. 板子复位后需从上位机重新启动 485.
- `-gap` 设定接收空闲分包时间, 单位 ms, 0 按波特率自动选取. 使用毫秒级轮询, 连续报文间隔太短可能合并. 单次最多 256 字节, 更长的接收流拆分记录. 每路有 256 字节的中断环和 544 字节的实时记录队列. 230400 baud 及以上优先用 DTC 直接接收一帧, 收满 256 字节后由中断环接续. 超长帧会分块记录, 不自动回显或应答. 高负载检查 Errors、Overrun、Lost、Skipped. RX 时间取最后一批数据读入时刻, TX 时间取开始发送时刻, 都按板端上电时间显示.

板载收发器为 MAX3485. SCI9 使用 P602 TX、P601 RX, P600 高电平发送. 手动写首字节后由 TXI 续发, TEI 在最后停止位移出后拉低 P600, 方向切换不靠延时估算. SCI1 仍用于 2 Mbaud 控制口.

## TTL 串口

打开 `/rs485.html?port=ttl`. 每路可独立配置[串口参数、收发、周期任务、RTU 和快捷帧](#rs-485). 点击运行中的通道可以切换查看, 其它通道继续工作. TX 接对端 RX, RX 接对端 TX, 并共地. 短接回环时请关闭自动回显.

- SCI0、SCI3、SCI9 各开一路, 合计最多三路 TTL. 使用板载 485 时它占 SCI9, SCI0 和 SCI3 仍可做 TTL. SCI1 的 P501/P502 留给 2 Mbaud 控制串口, SCI2 的 P302/P301 留给 WiFi, 不需要改跳线. P410/P411 留给 W25Q32, P109/P110 留给 CAN.
- 同一 SCI 的多种接线只能选一个. 切换接线、收发方向或把 SCI9 交给 485 前, 先停这一口. 选中的脚须处于 input, 停止时会恢复 input. 网页禁用冲突项, APP 也检查占用.
- `-lines both` 默认双向. `-lines rx` 只收, `-lines tx` 只发, 空下来的脚仍可做 GPIO. 只收或只发只能选普通收发模式. 同一 SCI 无法分成两个独立的单向串口.

| 接线号 | SCI | TX | RX | GND | 命令行 |
| --- | --- | --- | --- | --- | --- |
| 0 | 0 | J11-2 P101 | J11-3 P100 | J11-5 | `ttl start -rx P100` |
| 1 | 9 | J9-2 P203 | J9-3 P202 | J9-5 | `ttl start -rx P202` |
| 2 | 3 | U11-4 P409 | U11-3 P408 | U11-2 | `ttl start -rx P408` |
| 3 | 0 | J11-2 P101 | J11-7 P104 | J11-5 | `ttl start -rx P104` |
| 4 | 0 | J11-2 P101 | J9-1 P206 | J9-5 | `ttl start -rx P206` |
| 5 | 0 | R52 P205 | J11-3 P100 | J11-5 | `ttl start -tx P205 -rx P100` |
| 6 | 0 | R52 P205 | J11-7 P104 | J11-5 | `ttl start -tx P205 -rx P104` |
| 7 | 0 | R52 P205 | J9-1 P206 | J9-5 | `ttl start -tx P205 -rx P206` |

R52 是原理图第 8 页标 NC 的预留电阻位. P205 只在 R52 未焊时从 MCU 侧焊盘引出, 不要接 ESP 侧或焊通 R52. 接线 0 到 4 都可直接走排针.

启动省略 `-tx` 和 `-rx` 默认用接线 0. 两个参数都接受排针编号, 只给一个脚时按表从上到下找首个匹配. 多路运行时, 每次读写和停止都要指定接线, 即使单向也可以用完整的 TX/RX 组合定位. 只开一路时旧命令仍能用.

```sh
toolkit/bin/ra2l1 ttl start -rx J11-3 -baud 115200
toolkit/bin/ra2l1 ttl start -rx P408 -baud 9600 -lines tx
toolkit/bin/ra2l1 ttl list
toolkit/bin/ra2l1 ttl every -rx P408 -data AABB -period 100 -count 10
toolkit/bin/ra2l1 ttl send -rx P100 -data 5AA51234 -wait 200ms
toolkit/bin/ra2l1 ttl stop -rx P100
toolkit/bin/ra2l1 ttl stop -rx P408
```
