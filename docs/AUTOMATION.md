# 主机流程和板端规则

[返回首页](../README.md) · [连接设备](SETUP.md) · [仪器命令](LAB.md) · [板端指令编码](PROTOCOL.md#仪器和规则)

| 执行位置 | 网页 | 适合的任务 |
| --- | --- | --- |
| Linux 主机 | `/bench.html#run` | 多个工具依次操作, 检查返回值, 汇总结果, 执行收尾 |
| RA2L1 | `/#rule` | 收包、按键、定时等条件触发, 电脑断开后继续执行 |

以下命令从仓库根目录运行. 先设 `r=toolkit/bin/ra2l1`, 串口连接方法见安装指南.

## 主机流程

在 `/bench.html#run` 拖动步骤编排测试. 同一份 JSON 可以给网页、`ra2l1 run` 或 HTTP `POST /api/run`. 主机负责执行、检查 `Expect` 和运行 `Finally`. 例如在空闲板上点亮绿灯, 300 ms 后检查回读值, 最后关灯, 无需外接跳线.

```sh
toolkit/bin/ra2l1 run - <<'JSON'
{
  "Steps": [
    {"Op":"lab.board","Args":{"LED":4}},
    {"Op":"lab.board","DelayMS":300,"Expect":{"LEDRead":4}}
  ],
  "Finally": [{"Op":"lab.board","Args":{"LED":0}}]
}
JSON
```

成功时返回 `"OK":true` 和逐步结果. 走 WiFi 时将第一行的 `run -` 换成 `-tcp auto run -`. HTTP 调用需要工作台服务, 请求头 `X-RA-Link` 选 `uart` 或 `tcp`. 例如读取当前堆和任务栈水位.

```sh
curl -fsS -H 'X-RA-Link: uart' -H 'Content-Type: application/json' \
  -d '{}' http://127.0.0.1:28788/api/memory
```

### TTL 回环示例

打开 `/bench.html#run`, 可载入示例、添加步骤、拖动编号排序, 也可用箭头调整. 收尾步骤单独编排. 展开高级编辑可修改 JSON, 与命令行共用文件. 以下例子需要 J11-2 与 J11-3 短接, 开始前释放这两个脚, 关闭自动回显. 将 JSON 保存为 `test.json`. 文件、标准输入和 HTTP 请求体的格式相同.

```json
{
  "Steps": [
    {"Op":"ttl.start","Args":{"RXPin":"P100","Baud":115200}},
    {"Op":"ttl.send","Args":{"Text":"OK"}},
    {"Op":"ttl.read","Expect":{"Direction":"RX","Hex":"4F 4B"},"TimeoutMS":1000}
  ],
  "Finally": [{"Op":"ttl.stop"}]
}
```

```sh
$r run test.json
$r -tcp auto run - < test.json
curl -fsS -H 'Content-Type: application/json' -H 'X-RA-Link: tcp' \
  --data-binary @test.json http://127.0.0.1:28788/api/run
```

| Op | Args 示例 |
| --- | --- |
| info, memory, can.status, can.config, rs485.status, ttl.list, log.status | 省略 |
| gpio.list, gpio.get, gpio.set, gpio.pulse | `{"Pin":"J10-13","Mode":"low","MS":200}` 用于 pulse, set 省略 MS, get 只传 Pin |
| can.start, can.stop, can.send, can.read | start 用 `{"Rate":500,"Mode":"normal","Depth":128}`, send 用 `{"Frame":"321#112233"}` |
| can.every, can.reply, can.cancel | `{"Slot":2,"Trigger":"321","Frame":"322#CAFE"}` 用于 reply, every 将 Trigger 换成 Period 和 Count, cancel 只传 Slot |
| rs485 或 ttl 加 .start, .status, .stop, .send, .read, .every, .cancel | start 默认 115200 8N1, send 用 `{"Data":"00 FF","CRC":false}` 或 `{"Text":"OK"}`, every 加 Period 和 Count |
| log.start, log.stop, log.read | start 用 `{"Sources":["can","rs485"]}`, read 用 `{"Block":0}` |

- `ttl.list` 或 `POST /api/ttl/list` 一次返回 SCI0、SCI3、SCI9 的用途、接线、方向和计数, 不消耗数据. TTL 各步用 `RXPin` 和 `TXPin` 指定接线, `Lines` 仅在启动时传. 例如 `{"Op":"ttl.start","Args":{"RXPin":"P408","Lines":"tx","Baud":9600}}` 后跟 `{"Op":"ttl.send","Args":{"RXPin":"P408","Data":"AABB"}}`. 在 Finally 中用 `{"Op":"ttl.stop","Args":{"RXPin":"P408"}}` 释放这一路.
- 流程由主机执行, 共 1 到 128 步. DelayMS 是执行前延时, TimeoutMS 只用于有 Expect 的查询, 两者合计最多 180 秒. 每个 Expect 的所有字段必须在同一条返回值里精确匹配. 读取总线会消耗实时记录, 同时只留一个读取端. 自动等待不重发发送、设置或脉冲.
- 任一步失败即转到 Finally, 其中单步出错也继续收尾. 写入的电平或启动的外设不会自动撤销, 请在 Finally 里显式恢复. 结果看 OK 和 Results 中各步的 Value、ElapsedMS、Cleanup、Error. CLI 失败返回非零. 服务同一时间运行一份流程, 运行时不要从别的客户端改配置.
- 单步 HTTP 接口使用 POST, 请求体是该步的 Args 或 `{}`. 例如 `/api/gpio/get`、`/api/ttl/start`、`/api/log/status`. CAN 直接使用 `/api/start`、`/api/status` 等路径. `/api/ttl/about` 返回接线和波特率. `/api/log/clear` 需要 `{"Confirm":true}`, 流程不提供清空操作.

- [仪器接口](LAB.md) 可以作为 `lab.*` 步骤加入同一流程. [双回环示例](../tools/lab_run.json) 串起 ADC 回读、SPI、PWM、逻辑采集和 TTL 触发 GPIO, 接线见[实板测试](TESTING.md#回环与外部总线).

## 板端规则

- `/#rule` 在板端运行一条规则. 用下拉框选触发条件和动作, 拖动编号或用箭头排序, 点「部署并启动」才会运行. 展开「高级编辑」可以直接改 JSON. 来源可选 start、period、high、low、above、below、key、can、rs485、ttl、i2cWrite、spiRx. GPIO 和 ADC 在条件变为真时触发, ADC 阈值为 0 到 4095, 包括等于. 按键填 P001 或 P002. CAN 传十六进制 ID, TTL 指定接线. Prefix 按每条接收记录的起始字节匹配, CAN 最多 8 B, 串口最多 16 B. 规则不会取走主机的记录.
- Actions 可选 board、gpio、dac、dacOff、can、rs485、ttl、regWrite 和下文的控制流指令. 先开好对应通道. DelayMS 是每步执行前的延时, Interval 是完成后再次检测的间隔, 默认 100 ms. Once 只执行一轮. 忙时只保留一个待触发事件, 后续合并计入 Missed. 错误会停规则. 板端动作受主循环时延影响.
- 8 KiB Data Flash 的第 0 块留给 Bootloader. 1 到 4 号规则槽各 1 KiB, 名称最长 24 字节, 规则编码最长 988 字节. `presetSave` 覆盖指定槽, `presetDelete` 擦除指定槽. 先看 `presets`. CRC 错误的槽不能执行. 上电不自动启动规则. 编辑用的 JSON 可另存 ESP. 旧版 5 到 7 号块上的有效规则仍可运行和删除, 新快照不会覆盖这些规则.

下图使用「等 CAN、485 和 GPIO 全部满足后亮绿灯」示例. CAN 和 485 要先手动启动. 只想用板上按键和蜂鸣器时, 可直接试[持续鸣响示例](#板端控制流).

![组合等待 CAN、RS-485 和 GPIO, 全部满足后亮绿灯](images/rules.png)

下列操作分别演示收包转发和保存规则. `presetSave` 会覆盖指定位置, 先用 `presets` 查看空位.

```sh
$r lab arm '{"Trigger":"can","ID":"321","Prefix":"11","Once":true,"Actions":[{"Op":"rs485","Data":"AABB"}]}'
$r lab rule
$r lab disarm
$r lab presets
$r lab presetSave '{"Slot":4,"Name":"灯提示","Trigger":"period","Interval":200,"Once":true,"Actions":[{"Op":"board","LED":1},{"Op":"board","LED":0,"DelayMS":500}]}'
$r lab presetRun '{"Slot":4}'
```

### 等待收包与多个条件

在板端规则里添加「限时等待」或「一直等到条件成立」. 条件选单路来源, 或选「全部满足」「任一满足」后添加最多 8 条. 等待只暂停当前规则, 主机和其它外设照常工作. 启动等待不会自动打开任何总线, 先手动启动需要的 CAN、485 和 TTL. 可在「载入示例」试用组合等待.

以下示例要求 5 秒内收齐三种报文, 并在 P003 为高时亮绿灯. `WindowMS` 设为 200, 要求本次检查时三种报文都在最近 200 ms 内命中过. 实际接线请使用 J10-15 和 PMOD2 的 J11-3.

```sh
$r lab arm '{
    "Trigger":"start",
    "Actions":[
        {"Op":"wait", "Mode":"all", "TimeoutMS":5000, "WindowMS":200,
         "Conditions":[
            {"Mode":"can", "ID":"321", "Prefix":"A0", "Offset":1, "Mask":"F0"},
            {"Mode":"rs485", "Prefix":"01 03"},
            {"Mode":"ttl", "RXPin":"P100", "Prefix":"55 AA"},
            {"Mode":"high", "Pin":"P003"}
         ]},
        {"Op":"board", "LED":4}
    ]
}'
$r lab rule
```

- 等单个报文可直接用 `{"Op":"waitUntil","Mode":"can","ID":"321","Prefix":"11 22"}`. 多条件用 `Mode:"all"` 或 `Mode:"any"`, 条件数组内不再嵌套分组. `wait` 的 TimeoutMS 从开始等待计时, 超时停止规则并报告 Error 6. `waitUntil` 不填 TimeoutMS.
- CAN ID 使用十六进制, 1 到 3 位为标准帧, 8 位为扩展帧, 空或 `*` 表示不限 ID. TTL 用 RXPin、TXPin 选择接线, 建议按实际通道填写. Prefix 为空时任意数据均匹配. 填 HEX 时从零起算的 Offset 开始逐字节匹配, Mask 与 Prefix 等长, 只比较掩码为 1 的位. 例中 CAN 第 2 个数据字节需为 A0 到 AF. CAN 最多 8 字节, 485 和 TTL 最多比较 16 字节, 串口按单个接收包检查, 不跨包.
- 只匹配本步开始后产生的接收记录. 发送记录和之前积压的记录不计入, 也不取走实时队列. 多条条件同时匹配同一帧时都会命中. 循环再次进入时清空上轮命中. `DelayMS` 在进入等待前执行, 紧接发送等待快速应答时请留空.
- `all` 下报文可分先后到达, WindowMS 省略或为 0 时保留到本次等待结束, 非零时为 1 到 65535 ms 的有效期, 每次命中刷新. GPIO、按键、ADC 都在同一轮检查时重新读取, 不锁存之前的电平. `any` 在任一条件满足时继续, 不需要有效期.
- `lab rule` 在收包或组合等待期间附带 Wait, 包括 Mode、Count、Matched、TimeoutMS、WindowMS、RemainingMS. Matched 是位图, 第 1 条对应 bit 0. Web 同步显示编号和剩余时间. 每条动作编码后的参数不超过 255 B, 条件较多时可以缩短匹配字节或省略全 FF 掩码.

### 板端控制流

在 `/#rule` 板端规则页 的「载入示例」选择「持续鸣响，按 KEY2 停止」, 点「部署并启动」. 设备会持续鸣响, 直到检测到 KEY2 按下. 网页关闭或 WiFi 断开不影响执行. 如需提前结束, 点「停止」或执行 `$r lab disarm`. 设备面板的「持续鸣响」是手动控制, 在同一面板点「停止」即可静音.

AI 通过 `POST /api/lab/arm` 或命令行提交同一份 JSON. 下例无需用主机轮询或重复发包.

```sh
$r lab arm '{
    "Trigger": "start",
    "Actions": [
        {"Op":"board", "BeepHold":true},
        {"Op":"waitUntil", "Mode":"key", "Pin":"P002"},
        {"Op":"board", "BeepMS":0}
    ]
}'
```

- `start` 在下一轮主循环直接开始, 只运行一轮. 保存到 Data Flash 后也需要手动启动. 等待时 `lab rule` 可查到 Kind 12、Fires 1、Step 1, 停响后 Kind 0、Completed 1. Step 是本轮已走过的指令数, 循环中会累计.
- `if`、`wait`、`waitUntil` 和 `while` 共用条件. Mode 选 `key` 表示按下, `released` 表示松开, Pin 选 KEY1 的 P001 或 KEY2 的 P002. 两者都看当前按键状态. 如果已经按住, 等待按下会立即通过. 只想接受下一次按下, 先等松开再等按下. 短于轮询间隔的变化可能漏掉.
- `high`、`low` 检查排针电平. `above`、`below` 按 Threshold 比较 ADC 原始码, 含等于. 含 ADC 条件的规则与定时 ADC 互斥.
- `wait` 需要 TimeoutMS 1 到 65535, 超时停用并返回 Error 6. `waitUntil` 不填超时, 一直等待条件成立. 两种等待都允许主机继续查询和停止.
- `if` 可配 `else`. `repeat` 按 Times 重复 1 到 1000 次, `while` 每轮先检查条件, 不成立就跳过循环. 给这三种结构各配一个 `end`, 最多嵌套四层. `break` 跳到最内层循环结束之后, 可放在分支中. 每步都支持 DelayMS, 写在 `while` 上时每次判断前都会等待.
- 规则结束、出错或手动停用时会关闭该规则开启的持续鸣响. 如已从设备面板接管蜂鸣器, 规则退出会保留手动设置. 只改 LED 不算接管. 定时蜂鸣仍按设定时间自动停止. 其他输出保持原状态, 需要还原时应在流程中写明.
- 运行时最多 1024 B 字节码, 预设受单槽大小限制. 接线和回归命令见[测试指南](TESTING.md).

```sh
$r lab arm '{"Trigger":"period","Interval":100,"Once":true,"Actions":[{"Op":"repeat","Times":3},{"Op":"if","Mode":"high","Pin":"P003"},{"Op":"board","LED":2},{"Op":"else"},{"Op":"board","LED":4},{"Op":"end"},{"Op":"board","LED":0,"DelayMS":200},{"Op":"end","DelayMS":200}]}'
$r lab rule
$r lab disarm
```

`i2cWrite` 每收到一个写数据字节就匹配一次, Prefix 是映像偏移和数据, 最多 2 B. 只写指针不触发. `spiRx` 对每个收到的字节匹配, Prefix 最多 1 B. 留空匹配全部. 先启动对应从机. 动作在主循环执行, 对端要给规则留出处理时间, 同一事务内的立即响应由已装载的映像或回复序列决定.

```sh
$r lab i2cSlave '{"Device":"register"}'
$r lab arm '{"Trigger":"i2cWrite","Prefix":"10 AA","Interval":10,"Actions":[{"Op":"regWrite","Offset":18,"Data":"FE DC"}]}'
# 主机向 0x32 写 10 AA 后, 稍后从偏移 0x12 读两字节.
$r lab rule
$r lab disarm
$r lab i2cSlaveStop
```
