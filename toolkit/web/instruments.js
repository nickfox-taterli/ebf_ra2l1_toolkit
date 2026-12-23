"use strict";

// 页面只编辑下一次启动的参数. 定时刷新只更新运行数据, 不改用户正在输入的值.
const instrumentPages = ["i2cSlave", "spiSlave", "pattern", "meter"];
const emulatorProfiles = {
    register: ["32", "首字节选寄存器，连续读写自动递增。"],
    pcf8574: ["20", "直接读写 8 位锁存值，初值 FF，无地址指针。"],
    lm75: ["48", "指针 0 到 3 分别从偏移 00、02、04、06 开始。温度按 0.5 °C 编码。"],
    mpu6050: ["68", "75 返回 68。3B 起为三轴加速度大端值，6B 为电源管理。"],
    at24c02: ["50", "初始值 FF，写入在 8 字节页内回绕，连续读跨页。"],
};
const hexByte = (n) => n.toString(16).toUpperCase().padStart(2, "0");
function readHex(id) {
    const s = val(id).trim();
    if (!/^[a-f\d]{1,2}$/i.test(s)) throw Error("地址和偏移请用一到两位十六进制数");
    return parseInt(s, 16);
}
function setDevice() {
    const device = val("emulator");
    const [address, hint] = emulatorProfiles[device];
    el("slaveAddress").value = address;
    put("deviceHint", hint);
    el("tempArgs").hidden = device !== "lm75";
    el("imuArgs").hidden = device !== "mpu6050";
}
function emulatorArgs() {
    const Device = val("emulator"),
        Address = readHex("slaveAddress");
    if (Address < 8 || Address > 119) throw Error("从机地址请填 08 到 77");
    const args = {
        Device,
        Address,
        ReadOnly: el("readOnlyBus").checked,
        Offset: readHex("seedAt"),
        Data: val("seedData"),
    };
    if (Device === "lm75") args.Celsius = num("celsius");
    if (Device === "mpu6050") {
        args.Axes = val("imu")
            .trim()
            .split(/[ ,，]+/)
            .map(Number);
        if (
            args.Axes.length !== 3 ||
            !args.Axes.every((x) => Number.isInteger(x) && x >= -32768 && x <= 32767)
        )
            throw Error("X、Y、Z 各填一个有符号 16 位整数");
    }
    return args;
}
async function readMap() {
    const bytes = (await lab("regRead")).Data.split(" ");
    const rows = ["    " + Array.from({ length: 16 }, (_, i) => hexByte(i)).join(" ")];
    for (let i = 0; i < 256; i += 16)
        rows.push(hexByte(i) + "  " + bytes.slice(i, i + 16).join(" "));
    put("regs", rows.join("\n"));
}
let lastRX = 0;
function showSlave(id, s) {
    const iic = id === "i2cSlave";
    el(id + "Stop").disabled = !s.Running;
    if (iic) {
        lastRX = s.RX;
        el("readRegs").disabled = el("patchRegs").disabled = !s.Running;
        if (!s.Running) put("regs", "启动后可读取 256 字节映像");
    } else put("slaveRx", s.Data || "等待主机时钟");
    const state = el(id + "State");
    if (!s.Running) {
        state.textContent = "从机已停止";
        return;
    }
    state.replaceChildren(
        ...(iic
            ? [
                  line(s.Device + " · 0x" + hexByte(s.Address), s.ReadOnly ? "总线只读" : "已启用"),
                  line("接收 / 发送", s.RX + " / " + s.TX + " B"),
                  line("地址指针", "0x" + hexByte(s.Cursor)),
                  line("起始 / 停止", s.Starts + " / " + s.Stops),
              ]
            : [
                  line("运行中 · 模式 " + s.Mode, "回复长度 " + s.Length + " B"),
                  line("接收", s.Received + " B"),
                  line("下次回复偏移", s.Index),
                  line("错误标志", "0x" + hexByte(s.Error)),
              ]),
    );
}
async function slaveSetup(id, s) {
    const iic = id === "i2cSlave";
    const used = pinList.filter(
        (p) =>
            (iic ? ["P100", "P101"] : ["P100", "P101", "P102", "P103"]).includes(p.Name) &&
            p.Mode !== "input",
    );
    let reason = used.length ? "已占用 · " + used.map((p) => p.Name + " " + p.Mode).join("，") : "";
    if (!iic && !s.Running && (await api("log/status")).Sources) reason = "请先停止 Flash 记录";
    el(id + "Start").disabled = s.Running || !!reason;
    put(id + "Lock", s.Running ? "修改启动参数后，先停止再启动。" : reason);
    showSlave(id, s);
    if (iic && s.Running) await readMap();
}

// 引脚按端口位号排序, 一列固定对应一根线. 时长按各段步数比例绘制.
let patternHeld = false;
function genChannels(example = false) {
    const prev = example ? ["P100", "P101", "P102", "P103"] : checked("genPins");
    const options = pinList
        .filter((p) => p.Name[1] === val("genBank"))
        .sort((a, b) => a.Name.localeCompare(b.Name));
    el("genPins").replaceChildren(
        ...options.map((p) => {
            const used = p.Mode !== "input";
            const item = check(
                p.Name,
                pinLabel(p) + (used ? " · " + p.Mode : ""),
                prev.includes(p.Name),
                genPreview,
            );
            // 预览里选中的脚后来被其它工具占用, 仍允许从草稿取消勾选.
            if (used) {
                const box = item.querySelector("input");
                box.dataset.used = "1";
                box.disabled = !box.checked;
                box.onchange = () => {
                    box.disabled = true;
                    genPreview();
                };
            }
            return item;
        }),
    );
    genPreview();
}
function addSegment(levels, ticks = 1) {
    const row = node("div", "", "fields");
    function input(title, value, type) {
        const label = node("label", title),
            field = node("input", "");
        field.type = type;
        field.value = value;
        field.oninput = genPreview;
        if (type === "number") {
            field.min = 1;
            field.max = 1000;
        } else field.maxLength = 16;
        label.append(field);
        row.append(label);
    }
    input("电平 · 0/1", levels, "text");
    input("步数", ticks, "number");
    row.append(
        button("移除", () => {
            row.remove();
            genPreview();
        }),
    );
    el("genSegments").append(row);
    genPreview();
}
function genArgs() {
    const Segments = Array.from(el("genSegments").children, (row) => ({
        Levels: row.querySelector('input[type="text"]').value.trim(),
        Ticks: Number(row.querySelector('input[type="number"]').value),
    }));
    return { Pins: checked("genPins"), Segments, Hz: num("genHz"), Loop: el("genLoop").checked };
}
function genPreview() {
    const { Pins, Segments, Hz, Loop } = genArgs();
    const ticks = Segments.reduce((a, v) => a + v.Ticks, 0);
    const limit = Loop ? 256 : 1000;
    put("genOrder", Pins.length ? "从左到右 · " + Pins.join(" → ") : "请先勾选输出引脚");
    const valid =
        Pins.length &&
        ticks &&
        Number.isInteger(Hz) &&
        Hz >= 1 &&
        Hz <= 200000 &&
        ticks <= limit &&
        Segments.every(
            (s) =>
                Number.isInteger(s.Ticks) &&
                s.Ticks > 0 &&
                s.Levels.length === Pins.length &&
                /^[01]+$/.test(s.Levels),
        );
    const conflict = !!el("genPins").querySelector("input[data-used]:checked");
    el("patternStart").disabled = patternHeld || !valid || conflict;
    put(
        "genInfo",
        valid
            ? ticks +
                  " / " +
                  limit +
                  " 步 · " +
                  ((ticks * 1000) / Hz).toFixed(3) +
                  " ms" +
                  (conflict && !patternHeld ? " · 引脚占用" : "")
            : "每段填 " + Pins.length + " 位电平 · 总长 1 到 " + limit + " 步",
    );
    const c = el("genPreview");
    c.hidden = !valid;
    if (!valid) return;
    c.style.height = 24 + Math.max(3, Pins.length) * 36 + "px";
    const plot = chart("genPreview", Pins.length);
    if (!plot) return;
    const { g, h, w } = plot;
    Pins.forEach((pin, i) => {
        const mid = ((i + 0.5) * h) / Pins.length;
        g.fillText(pin, 5, mid);
        g.strokeStyle = i % 2 ? "#8fc5ff" : "#69dfbf";
        g.lineWidth = 2;
        g.beginPath();
        let x = 47;
        for (const v of Segments) {
            const y = mid + (v.Levels[i] === "1" ? -10 : 10);
            g.lineTo(x, y);
            x += (v.Ticks * w) / ticks;
            g.lineTo(x, y);
        }
        g.stroke();
    });
}
function genExample() {
    el("genBank").value = "1";
    el("genSegments").replaceChildren();
    el("genHz").value = "4000";
    el("genLoop").checked = true;
    genChannels(true);
    for (const bits of ["1111", "0110", "0100", "0000"]) addSegment(bits);
}
function showPattern(s) {
    patternHeld = !!s.Ticks;
    el("patternStop").disabled = !patternHeld;
    const label = s.Running ? (s.Loop ? "循环中" : "输出中") : "已完成 · 保持末态";
    put(
        "patternState",
        patternHeld
            ? [label, s.Pins.join(" "), s.Hz + " Hz", s.Ticks + " 步"].join(" · ")
            : "当前无输出",
    );
    genPreview();
}

let meterActive = false;
function meterRange() {
    const route = routePWM(val("meterPin"));
    const wide = route && /[12]/.test(route);
    const clock = 48000000 / num("meterDivider");
    el("meterStart").disabled =
        meterActive ||
        !route ||
        !!el("meterPin").selectedOptions[0]?.disabled ||
        !Number.isInteger(num("meterCount")) ||
        num("meterCount") < 1 ||
        num("meterCount") > 1024;
    put(
        "meterHint",
        (wide ? 32 : 16) +
            " 位计数 · 每拍 " +
            (1e6 / clock).toFixed(4) +
            " µs · 周期需小于 " +
            (((wide ? 2 ** 32 : 65536) / clock) * 1000).toFixed(2) +
            " ms",
    );
}
function showMeter(s) {
    meterActive = s.Active;
    el("meterStop").disabled = !s.Active;
    meterRange();
    put(
        "meterState",
        s.Active
            ? [
                  s.Pin,
                  s.Count + " / " + s.Samples + " 周期",
                  s.Clock + " Hz",
                  s.Error ? "捕获异常 · 请检查信号及分频" : s.Running ? "采集中" : "已完成",
              ].join(" · ")
            : "已释放",
    );
    const metrics = el("meterMetrics");
    metrics.replaceChildren();
    put("meterTicks", "等待边沿");
    if (!s.Count) return;
    const us = (v) => v.toFixed(3) + " µs";
    metrics.replaceChildren(
        line("频率", s.Frequency.toFixed(3) + " Hz"),
        line("占空比", s.Duty.toFixed(2) + " %"),
        line("平均周期", us(s.PeriodUS)),
        line("高 / 低脉宽", us(s.HighUS) + " / " + us(s.LowUS)),
        line(
            "最短 / 最长周期",
            us((s.MinTicks * 1e6) / s.Clock) + " / " + us((s.MaxTicks * 1e6) / s.Clock),
        ),
    );
    put(
        "meterTicks",
        [
            "序号     周期拍数     高电平拍数",
            ...s.Captures.map(([period, high], i) =>
                [i + 1, period, high].map((v, j) => String(v).padStart(j ? 12 : 3)).join(" "),
            ),
        ].join("\n"),
    );
}
function timerFor(pin) {
    return routePWM(pin)?.slice(0, -1);
}
async function refreshInstrument(id) {
    const s = await lab(id + "Status");
    if (id === "meter") {
        const outputs = await lab("pwmList");
        const opts = pinList
            .filter((p) => timerFor(p.Name))
            .map((p) => {
                const blocked =
                    outputs.some((o) => timerFor(o.Pin) === timerFor(p.Name)) || p.Mode !== "input";
                return [p.Name, pwmPinText(p.Name) + (blocked ? " · 占用" : ""), blocked];
            });
        select("meterPin", opts, s.Pin || val("meterPin") || "P103");
        showMeter(s);
    } else if (id === "pattern") {
        const first = !val("genBank");
        select(
            "genBank",
            [...new Set(pinList.map((p) => p.Name[1]))].sort().map((v) => [v, "PORT " + v]),
            first ? "1" : undefined,
        );
        if (first) genExample();
        else genChannels();
        showPattern(s);
    } else await slaveSetup(id, s);
}
async function pollInstrument(id) {
    const s = await lab(id + "Status");
    if (page !== id || busy) return;
    // AI 或另一浏览器启停时同步互斥选项, 采集完成但保持结果仍算占用.
    const held = id === "meter" ? s.Active : id === "pattern" ? !!s.Ticks : s.Running;
    if (held === el(id + "Stop").disabled) return refresh();
    if (id === "i2cSlave" && held && lastRX !== s.RX) await readMap();
    if (id === "meter") showMeter(s);
    else if (id === "pattern") showPattern(s);
    else showSlave(id, s);
}
function initInstruments() {
    el("emulator").onchange = setDevice;
    setDevice();
    el("slaveMode").onchange = () =>
        put(
            "spiFrame",
            num("slaveMode") % 2
                ? "允许 CS 拉低后连续收发多字节。"
                : "模式 0、2 每传完一字节须先拉高 CS，再重新选中。",
        );
    el("slaveMode").onchange();
    bind("readRegs", readMap);
    bind("patchRegs", async () => {
        await lab("regWrite", { Offset: readHex("regAt"), Data: val("regData") });
        await readMap();
    });
    el("genBank").onchange = () => genChannels();
    el("genHz").oninput = el("genLoop").onchange = genPreview;
    el("genExample").onclick = genExample;
    el("genAdd").onclick = () => addSegment("0".repeat(checked("genPins").length));
    el("meterCount").oninput = el("meterDivider").onchange = el("meterPin").onchange = meterRange;
    const args = {
        pattern: genArgs,
        meter: () => ({
            Pin: val("meterPin"),
            Samples: num("meterCount"),
            Divider: num("meterDivider"),
        }),
        i2cSlave: emulatorArgs,
        spiSlave: () => ({ Mode: num("slaveMode"), Data: val("slaveTx") }),
    };
    for (const id of instrumentPages) {
        for (const start of [true, false]) {
            bind(id + (start ? "Start" : "Stop"), async () => {
                await lab(id + (start ? "" : "Stop"), start ? args[id]() : {});
                await refresh();
            });
        }
    }
}
