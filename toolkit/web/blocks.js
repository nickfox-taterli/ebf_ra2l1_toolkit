"use strict";

// 同一套编辑器服务两个入口. 板端规则以 Actions 为动作列表,
// 上位机流程分 Steps 和 Finally. 只改当前字段, 导入的扩展参数保留原样.
function blockEditor(source, device) {
    const area = document.getElementById("blocks");
    const events = {
        start: "启动后立即执行一次",
        period: "定时",
        high: "高电平",
        low: "低电平",
        above: "ADC ≥ 阈值",
        below: "ADC ≤ 阈值",
        key: "按键按下",
        can: "收到 CAN 帧",
        rs485: "收到 RS-485",
        ttl: "收到 TTL",
        i2cWrite: "I²C 从机收到写入",
        spiRx: "SPI 从机收到字节",
    };
    const actions = {
        board: "指示灯与蜂鸣器",
        gpio: "设置引脚",
        dac: "输出 DAC",
        dacOff: "关闭 DAC",
        can: "发送 CAN",
        rs485: "发送 RS-485",
        ttl: "发送 TTL",
        regWrite: "更新从机寄存器",
        if: "如果",
        else: "否则",
        repeat: "重复执行",
        while: "条件成立时循环",
        break: "跳出当前循环",
        end: "结束分支或循环",
        wait: "限时等待",
        waitUntil: "一直等到条件成立",
    };
    const steps = {
        info: "设备信息",
        memory: "查看内存",
        "lab.runtime": "运行数据",
        "lab.checkpoint": "保存运行快照",
        "gpio.get": "读取引脚",
        "gpio.set": "设置引脚",
        "gpio.pulse": "引脚脉冲",
        "lab.board": actions.board,
        "lab.temperature": "芯片温度",
        "lab.adc": "读取 ADC",
        "lab.dac": actions.dac,
        "lab.dacOff": actions.dacOff,
        "lab.pwm": "输出 PWM",
        "lab.pwmOff": "关闭 PWM",
        "lab.scan": "扫描 I²C",
        "lab.rule": "规则状态",
        "lab.disarm": "停用规则",
        "log.start": "开始记录",
        "log.status": "记录进度",
        "log.stop": "停止记录",
        "ttl.list": "串口列表",
    };
    for (const [port, title] of [
        ["can", "CAN"],
        ["rs485", "RS-485"],
        ["ttl", "TTL"],
    ]) {
        for (const [op, name] of Object.entries({
            start: "启动",
            status: "状态",
            send: "发送",
            read: "读取",
            stop: "停止",
        }))
            steps[port + "." + op] = title + " · " + name;
    }
    const keys = { P001: "KEY1 · P001", P002: "KEY2 · P002" };
    const modes = { high: "置 1", low: "置 0", "od-low": "开漏拉低", "od-release": "开漏释放" };
    let pins = [],
        routes = [],
        model;
    function saveModel(repaint = false) {
        source.value = JSON.stringify(model, null, 2);
        source.dispatchEvent(new Event("input"));
        if (repaint) draw();
    }
    function btn(text, fn) {
        const b = node("button", text);
        b.type = "button";
        b.onclick = fn;
        return b;
    }
    function choice(items, value, change) {
        const select = node("select", "");
        for (const [key, text] of Object.entries(items)) select.add(new Option(text, key));
        if (!Object.hasOwn(items, value)) select.add(new Option(String(value), value));
        select.value = value;
        select.onchange = () => change(select.value);
        return select;
    }
    function field(container, title, control) {
        control.setAttribute("aria-label", title);
        const label = node("label", title);
        label.append(control);
        container.append(label);
        return control;
    }
    function edit(box, o, key, title, options = {}) {
        const initial = o[key] ?? options.fallback ?? "";
        function change(value) {
            if (value === "") delete o[key];
            else o[key] = options.number ? Number(value) : value;
            if (key === "Mode" && !Object.hasOwn(modes, value)) delete o.MS;
            saveModel(Boolean(options.rebuild));
        }
        if (options.choices) return field(box, title, choice(options.choices, initial, change));
        const c = node("input", "");
        c.type = options.number ? "number" : "text";
        if (options.number) {
            c.min = "0";
            c.max = options.max ?? 65535;
        }
        c.value = initial;
        c.placeholder = options.hint ?? "";
        c.oninput = () => change(c.value);
        return field(box, title, c);
    }
    function number(box, o, key, title, fallback, max) {
        return edit(box, o, key, title, { fallback, number: true, max });
    }
    function tick(box, title, checked, change) {
        const c = node("input", "");
        c.type = "checkbox";
        c.checked = checked;
        c.onchange = () => {
            change(c.checked);
            saveModel();
        };
        field(box, title, c).className = "block-check";
    }
    function pin(box, o, kind = "gpio") {
        const choices = {};
        for (const p of pins) {
            if (kind === "adc" && !/\bAN\d+/.test(p.Functions)) continue;
            if (kind === "pwm" && !/\bGTIOC[124578]/.test(p.Functions)) continue;
            const value = o.Pin === p.Pin ? p.Pin : p.Name;
            choices[value] = p.Pin + " · " + p.Name + (p.Mode !== "input" ? " · " + p.Mode : "");
        }
        if (kind === "adc") choices.P000 = "P000 · 电位器";
        edit(box, o, "Pin", "接线", { choices });
    }
    function route(box, o) {
        const options = {};
        let active;
        routes.forEach((r, i) => {
            options[i] =
                "SCI" + r.SCI + " · TX " + r.TX + " " + r.TXPin + " / RX " + r.RX + " " + r.RXPin;
            if (
                active == null &&
                (o.TXPin || o.RXPin) &&
                (!o.TXPin || [r.TX, r.TXPin].includes(o.TXPin)) &&
                (!o.RXPin || [r.RX, r.RXPin].includes(o.RXPin))
            )
                active = i;
        });
        if (active == null || !device)
            options[""] =
                active == null && (o.TXPin || o.RXPin)
                    ? [o.TXPin, o.RXPin].join(" / ")
                    : device
                      ? "请选择接线"
                      : "默认通道";
        field(
            box,
            "TTL 接线",
            choice(options, active ?? "", (value) => {
                delete o.TXPin;
                delete o.RXPin;
                if (value !== "") {
                    o.TXPin = routes[value].TXPin;
                    o.RXPin = routes[value].RXPin;
                }
                saveModel(true);
            }),
        );
    }
    function trigger() {
        const card = node("div", "", "block-trigger");
        const box = node("div", "", "block-fields");
        field(
            box,
            "触发条件",
            choice(events, model.Trigger, (t) => {
                const params = {
                    key: { Pin: "P001" },
                    can: { ID: "321" },
                    ttl: { RXPin: "P100" },
                    high: { Pin: "P003" },
                    low: { Pin: "P003" },
                    above: { Pin: "P003", Threshold: 2048 },
                    below: { Pin: "P003", Threshold: 2048 },
                };
                model = {
                    Trigger: t,
                    Interval: model.Interval ?? 100,
                    Once: model.Once ?? true,
                    ...params[t],
                    Actions: model.Actions,
                };
                if (t === "start") {
                    delete model.Interval;
                    delete model.Once;
                }
                saveModel(true);
            }),
        );
        const t = model.Trigger;
        if (t === "key") edit(box, model, "Pin", "按键", { choices: keys });
        if (["high", "low"].includes(t)) pin(box, model);
        if (["above", "below"].includes(t)) {
            pin(box, model, "adc");
            number(box, model, "Threshold", "原始码", 0, 4095);
        }
        if (t === "ttl") route(box, model);
        if (t === "can") edit(box, model, "ID", "帧 ID · HEX");
        if (["can", "rs485", "ttl"].includes(t))
            edit(box, model, "Prefix", "前缀 · HEX", { hint: "留空匹配全部" });
        if (t === "i2cWrite")
            edit(box, model, "Prefix", "寄存器偏移、数据 · HEX", {
                hint: "10 AA 或 10，留空匹配全部",
            });
        if (t === "spiRx") edit(box, model, "Prefix", "接收字节 · HEX", { hint: "留空匹配全部" });
        if (t !== "start") {
            number(box, model, "Interval", "间隔 ms", 100, 86400000);
            tick(box, "只执行一次", !!model.Once, (v) => (model.Once = v));
        }
        card.append(box);
        area.append(card);
    }
    function defaults(op) {
        const args = {
            board: {},
            regWrite: { Offset: 0, Data: "01" },
            if: { Mode: "high", Pin: "P003" },
            repeat: { Times: 3 },
            while: { Mode: "released", Pin: "P002" },
            waitUntil: { Mode: "key", Pin: "P002" },
            wait: { Mode: "high", Pin: "P003", TimeoutMS: 1000 },
            gpio: { Pin: "P407", Mode: "low" },
            dac: { Code: 2048 },
            can: { Frame: "321#01" },
            rs485: { Data: "01 03" },
            ttl: { RXPin: "P100", Text: "OK" },
            "gpio.get": { Pin: "P003" },
            "gpio.set": { Pin: "P407", Mode: "input" },
            "gpio.pulse": { Pin: "P407", Mode: "high", MS: 100 },
            "lab.pwm": { Pin: "P101", Hz: 1000, Duty: 500 },
            "lab.pwmOff": { Pin: "P101" },
            "lab.adc": { Pin: "P003" },
            "log.start": { Sources: ["can", "rs485"] },
        };
        if (device) return { Op: op, ...args[op] };
        const [port, verb] = op.split(".");
        const a = port === "lab" ? args[verb] : verb === "send" ? args[port] : args[op];
        return { Op: op, Args: a ?? (port === "ttl" && verb !== "list" ? { RXPin: "P100" } : {}) };
    }
    const signals = {
        key: events.key,
        released: "按键松开",
        high: events.high,
        low: events.low,
        above: events.above,
        below: events.below,
    };
    const packetModes = { can: events.can, rs485: events.rs485, ttl: events.ttl };
    const groups = { all: "全部满足", any: "任一满足" };
    const isGroup = (mode) => Object.hasOwn(groups, mode);
    const isPacket = (mode) => Object.hasOwn(packetModes, mode);
    function defaultTest(mode) {
        if (mode === "ttl") return { Mode: mode, RXPin: "P100" };
        if (mode === "can") return { Mode: mode, ID: "321" };
        if (mode === "rs485") return { Mode: mode };
        if (mode === "key" || mode === "released") return { Mode: mode, Pin: "P002" };
        return { Mode: mode, Pin: "P003" };
    }
    // 把单个条件改成组时保留原参数. all 与 any 互换也不丢各行配置.
    function setTest(a, mode) {
        const old = {};
        for (const key of [
            "Mode",
            "Pin",
            "Threshold",
            "ID",
            "Prefix",
            "Mask",
            "Offset",
            "TXPin",
            "RXPin",
            "Conditions",
            "WindowMS",
        ]) {
            if (key in a) {
                old[key] = a[key];
                delete a[key];
            }
        }
        if (isGroup(mode)) {
            a.Mode = mode;
            a.Conditions = old.Conditions || [
                old,
                defaultTest(isPacket(old.Mode) ? "high" : "can"),
            ];
        } else {
            const next = defaultTest(mode);
            const samePins = [
                ["high", "low"],
                ["above", "below"],
                ["key", "released"],
            ].find((pair) => pair.includes(old.Mode) && pair.includes(mode));
            if (samePins) Object.assign(next, old, { Mode: mode });
            Object.assign(a, next);
        }
        saveModel(true);
    }
    function conditionFields(box, a, wait, root = true) {
        const options = { ...signals };
        if (wait) Object.assign(options, packetModes);
        if (root && wait) Object.assign(options, groups);
        field(
            box,
            root ? "条件" : "信号来源",
            choice(options, a.Mode, (mode) => setTest(a, mode)),
        );
        if (isPacket(a.Mode)) {
            if (a.Mode === "ttl") route(box, a);
            if (a.Mode === "can") edit(box, a, "ID", "帧 ID · HEX", { hint: "留空匹配全部" });
            edit(box, a, "Prefix", "匹配数据 · HEX", { hint: "留空匹配整包" });
            number(box, a, "Offset", "偏移 · 字节", 0, a.Mode === "can" ? 7 : 255);
            edit(box, a, "Mask", "掩码 · HEX", { hint: "默认全 FF" });
        } else if (a.Mode === "key" || a.Mode === "released") {
            edit(box, a, "Pin", "按键", { choices: keys });
        } else if (!isGroup(a.Mode)) {
            const analog = ["above", "below"].includes(a.Mode);
            pin(box, a, analog ? "adc" : "gpio");
            if (analog) number(box, a, "Threshold", "原始码", 0, 4095);
        }
    }
    function conditionGroup(box, a) {
        const list = (a.Conditions ??= []);
        const bus = list.some((c) => isPacket(c.Mode));
        if (a.Mode === "all" && bus) number(box, a, "WindowMS", "报文有效期 ms", 0, 65535);
        if (!bus && a.WindowMS) {
            delete a.WindowMS;
            saveModel();
        }
        const area = node("div", "", "waitGroup");
        list.forEach((c, i) => {
            const row = node("div", "", "waitRow");
            const fields = node("div", "", "block-fields");
            conditionFields(fields, c, true, false);
            const remove = btn("移除", () => {
                list.splice(i, 1);
                saveModel(true);
            });
            remove.disabled = list.length === 1;
            remove.setAttribute("aria-label", "移除条件 " + (i + 1));
            row.append(node("b", String(i + 1)), fields, remove);
            area.append(row);
        });
        const add = btn("＋ 添加条件", () => {
            list.push(defaultTest("high"));
            saveModel(true);
        });
        add.disabled = list.length >= 8;
        area.append(add);
        box.append(area);
        box.append(
            node(
                "small",
                a.Mode === "any"
                    ? "任一条命中即继续执行。"
                    : "电平和按键看当前状态。报文有效期填 0 时，命中保留到本次等待结束。",
            ),
        );
    }
    function properties(box, item) {
        number(box, item, "DelayMS", "执行前等待 ms", 0, device ? 65535 : 180000);
        const op = item.Op;
        const [group, verb] = op.split(".");
        const kind = device ? op : group === "lab" ? verb : verb === "send" ? group : op;
        const a = device ? item : (item.Args ??= {});
        if ((!device && group === "ttl" && verb !== "list") || (device && kind === "ttl"))
            route(box, a);
        if (["if", "wait", "waitUntil", "while"].includes(kind)) {
            const wait = kind === "wait" || kind === "waitUntil";
            conditionFields(box, a, wait);
            if (kind === "wait") number(box, a, "TimeoutMS", "超时 ms", 1000, 65535).min = "1";
            if (wait && isGroup(a.Mode)) conditionGroup(box, a);
        } else if (kind === "repeat") number(box, a, "Times", "重复次数", 3, 1000);
        else if (kind === "regWrite") {
            number(box, a, "Offset", "偏移 · 十进制", 0, 255);
            edit(box, a, "Data", "写入 · HEX");
        } else if (kind === "board") {
            const colors = {
                0: "全灭",
                1: "红",
                2: "蓝",
                3: "红 + 蓝",
                4: "绿",
                5: "红 + 绿",
                6: "蓝 + 绿",
                7: "全亮",
                "": "保持",
            };
            edit(box, a, "LED", "指示灯", { choices: colors, number: true });
            const beep = a.BeepHold
                ? "hold"
                : a.BeepMS === 0
                  ? "stop"
                  : a.BeepMS > 0
                    ? "timed"
                    : "keep";
            field(
                box,
                "蜂鸣器",
                choice(
                    { keep: "保持", timed: "定时鸣响", hold: "持续鸣响", stop: "停止" },
                    beep,
                    (v) => {
                        delete a.BeepHold;
                        delete a.BeepMS;
                        if (v === "hold") a.BeepHold = true;
                        if (v === "stop") a.BeepMS = 0;
                        if (v === "timed") a.BeepMS = 150;
                        saveModel(true);
                    },
                ),
            );
            if (beep === "timed") number(box, a, "BeepMS", "蜂鸣 ms", 150, 65534).min = "1";
        } else if (kind === "gpio" || group === "gpio") {
            pin(box, a);
            if (op === "gpio.get") {
                const v = item.Expect?.Level;
                field(
                    box,
                    "检查电平",
                    choice(
                        { "": "仅读取", true: "期望高", false: "期望低" },
                        v === undefined ? "" : String(v),
                        (value) => {
                            if (!item.Expect) item.Expect = {};
                            if (!value) {
                                delete item.Expect.Level;
                                delete item.TimeoutMS;
                            } else item.Expect.Level = value === "true";
                            saveModel(true);
                        },
                    ),
                );
                if (v !== undefined) number(box, item, "TimeoutMS", "超时 ms", 0, 180000);
            } else {
                const values =
                    op === "gpio.pulse"
                        ? modes
                        : { ...modes, input: "释放为输入", pullup: "上拉输入" };
                if (a.Mode === "release") a.Mode = "input";
                edit(box, a, "Mode", "电平模式", { choices: values, rebuild: true });
                if ((device || op === "gpio.pulse") && Object.hasOwn(modes, a.Mode))
                    number(box, a, "MS", "脉冲 ms", 0);
            }
        } else if (kind === "dac") number(box, a, "Code", "DAC 码", 0, 4095);
        else if (kind === "pwm" || kind === "pwmOff") {
            pin(box, a, "pwm");
            if (kind === "pwm") {
                number(box, a, "Hz", "频率 Hz", 1000, 1000000);
                number(box, a, "Duty", "占空比 ‰", 500, 999);
            }
        } else if (kind === "adc" && !a.Pins?.length) pin(box, a, "adc");
        else if (kind === "can") edit(box, a, "Frame", "ID#数据 · HEX");
        else if (["rs485", "ttl"].includes(kind)) {
            const text = a.Text !== undefined;
            field(
                box,
                "编码",
                choice({ Data: "HEX", Text: "文本" }, text ? "Text" : "Data", (key) => {
                    delete a.Text;
                    delete a.Data;
                    a[key] = "";
                    saveModel(true);
                }),
            );
            edit(box, a, text ? "Text" : "Data", "发送内容");
            tick(box, "追加 CRC16", !!a.CRC, (v) => (a.CRC = v));
        } else if (op === "log.start") {
            for (const [key, label] of Object.entries({
                can: "CAN",
                rs485: "485",
                ttl: "TTL",
                gpio: "GPIO",
            }))
                tick(box, label, a.Sources?.includes(key), (v) => {
                    a.Sources = (a.Sources || []).filter((x) => x !== key);
                    if (v) a.Sources.push(key);
                });
        } else if (op === "can.start") {
            number(box, a, "Rate", "速率 kbit/s", 500, 1000);
            edit(box, a, "Mode", "模式", {
                choices: { normal: "正常", listen: "只听" },
                fallback: "normal",
            });
        } else if (verb === "start" && ["ttl", "rs485"].includes(group)) {
            number(box, a, "Baud", "波特率", 115200, 2000000);
        }
        if (!device && item.Expect && op !== "gpio.get" && Object.keys(item.Expect).length)
            box.append(
                node(
                    "small",
                    "检查 " +
                        JSON.stringify(item.Expect) +
                        " · 最多等待 " +
                        (item.TimeoutMS || 0) +
                        " ms",
                ),
            );
        if (!device && (!Object.hasOwn(steps, op) || a.Pins?.length))
            box.append(node("small", "扩展参数 " + JSON.stringify(a)));
    }
    function group(key, title) {
        const list = model[key] ?? [];
        const palette = device ? actions : steps;
        const head = node("div", "", "block-bar");
        const add = choice(palette, Object.keys(palette)[0], () => {});
        add.setAttribute("aria-label", "添加到" + title);
        head.append(
            node("b", title + " · " + list.length),
            add,
            btn("＋ 添加", () => {
                list.push(defaults(add.value));
                model[key] = list;
                saveModel(true);
                area.querySelectorAll('[data-list="' + key + '"]')[list.length - 1].scrollIntoView({
                    block: "nearest",
                });
            }),
        );
        area.append(head);
        function move(from, to) {
            if (to < 0 || to >= list.length || from === to) return;
            list.splice(to, 0, list.splice(from, 1)[0]);
            saveModel(true);
        }
        let dragged = -1,
            depth = 0;
        list.forEach((item, i) => {
            const card = node("div", "", "block-card");
            card.dataset.list = key;
            if (device) {
                if (["end", "else"].includes(item.Op)) depth = Math.max(0, depth - 1);
                card.style.marginLeft = Math.min(depth, 4) * 3 + "%";
                if (["if", "repeat", "while", "else"].includes(item.Op)) depth++;
            }
            const row = node("div", "", "block-bar");
            const grip = node("b", "⠿  " + (i + 1), "grip");
            grip.title = "拖动调整顺序";
            grip.draggable = true;
            grip.ondragstart = (e) => {
                e.dataTransfer.effectAllowed = "move";
                e.dataTransfer.setData("text/plain", String(i + 1));
                dragged = i;
            };
            grip.ondragend = () => {
                dragged = -1;
            };
            card.ondragover = (e) => {
                if (dragged < 0) return;
                e.preventDefault();
                card.classList.add("drop");
            };
            card.ondragleave = () => card.classList.remove("drop");
            card.ondrop = (e) => {
                e.preventDefault();
                card.classList.remove("drop");
                if (dragged >= 0) move(dragged, i);
            };
            const up = btn("↑", () => move(i, i - 1)),
                down = btn("↓", () => move(i, i + 1));
            up.title = "上移";
            down.title = "下移";
            up.disabled = i === 0;
            down.disabled = i === list.length - 1;
            row.append(
                grip,
                node("strong", palette[item.Op] ?? item.Op),
                up,
                down,
                btn("删除", () => {
                    list.splice(i, 1);
                    saveModel(true);
                }),
            );
            const box = node("div", "", "block-fields");
            properties(box, item);
            card.append(row, box);
            area.append(card);
        });
    }
    function draw() {
        area.replaceChildren();
        if (device) {
            trigger();
            group("Actions", "执行动作");
        } else {
            group("Steps", "流程步骤");
            group("Finally", "结束时执行");
        }
    }
    function reload() {
        try {
            model = JSON.parse(source.value);
            if (!Array.isArray(device ? model.Actions : model.Steps) || (device && !model.Trigger))
                throw Error("需要有效的规则或流程");
            draw();
        } catch (e) {
            area.replaceChildren(node("p", "请在高级编辑中检查内容 · " + e.message));
            source.closest("details").open = true;
        }
    }
    source.addEventListener("change", reload);
    return {
        reload,
        async connect() {
            reload();
            pins = (await api("gpio/list")).filter((p) => p.Mode !== "fixed" && p.Name !== "P200");
            routes = (await api("ttl/about")).routes;
            reload();
        },
    };
}
