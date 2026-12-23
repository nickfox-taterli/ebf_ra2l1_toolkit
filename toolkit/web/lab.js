"use strict";
const el = (id) => document.getElementById(id);
const val = (id) => el(id).value;
const num = (id) => Number(val(id));
const put = (id, text) => (el(id).textContent = text);
function node(tag, text, cls = "") {
    const n = document.createElement(tag);
    n.textContent = text;
    n.className = cls;
    return n;
}
function toast(message = "", error = false) {
    const n = el("note");
    n.textContent = message;
    n.hidden = !message;
    n.classList.toggle("error", error);
}
let page,
    rev = 0,
    busy = false,
    loading = false;
async function api(path, args = {}) {
    try {
        const v = await boardAPI(path, args);
        put("link", "已连接");
        el("link").classList.add("good");
        return v;
    } catch (e) {
        if (/连接失败|检查串口|TCP 应答|未收到|fetch/i.test(e.message)) {
            put("link", "连接异常");
            el("link").classList.remove("good");
        }
        throw e;
    }
}
const lab = (op, args) => api("lab/" + op, args);
async function perform(fn, button) {
    if (busy) return;
    busy = true;
    if (button) button.setAttribute("aria-busy", "true");
    toast();
    try {
        await fn();
    } catch (e) {
        toast(e.message, true);
    } finally {
        busy = false;
        if (button) button.removeAttribute("aria-busy");
    }
}
function bind(id, fn) {
    el(id).onclick = () => perform(fn, el(id));
}
function button(label, fn) {
    const b = node("button", label);
    b.onclick = () => perform(fn, b);
    return b;
}
function line(name, txt, ...rest) {
    const n = node("div", "", "lineItem");
    n.append(node("b", name), node("span", txt), ...rest);
    return n;
}
function check(value, label, selected = false, fn = () => {}) {
    const input = document.createElement("input");
    input.type = "checkbox";
    input.value = value;
    input.checked = selected;
    input.onchange = fn;
    const item = node("label", "");
    item.append(input, document.createTextNode(label));
    return item;
}
const checked = (id) => Array.from(el(id).querySelectorAll("input:checked"), (n) => n.value);
function select(id, options, initial) {
    const s = el(id),
        v = initial ?? s.value;
    s.replaceChildren(
        ...options.map(([value, text, disabled]) => {
            const o = new Option(text, value);
            o.disabled = !!disabled;
            return o;
        }),
    );
    if (options.some((o) => String(o[0]) === v)) s.value = v;
}
function download(blob, name) {
    const url = URL.createObjectURL(blob),
        link = node("a", "");
    link.href = url;
    link.download = name;
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 2000);
}
function csv(name, rows) {
    download(
        new Blob([rows.map((r) => r.join(",")).join("\n")], { type: "text/csv" }),
        name + ".csv",
    );
}

// 画布按实际像素密度重绘, 浏览器缩放不改变原始采样点.
const palette = [
    "#5fe3bc",
    "#8ac8ff",
    "#ffc579",
    "#e8a8ff",
    "#ff978c",
    "#c7e987",
    "#77d1e8",
    "#ff9cc7",
];
function chart(id, lanes = 4) {
    const c = el(id),
        w = c.clientWidth,
        h = c.clientHeight;
    if (!w) return;
    const d = window.devicePixelRatio || 1;
    c.width = w * d;
    c.height = h * d;
    const g = c.getContext("2d");
    g.scale(d, d);
    g.fillStyle = "#0e1621";
    g.fillRect(0, 0, w, h);
    g.translate(0, 12);
    const dw = w - 57,
        dh = h - 24;
    g.strokeStyle = "#233447";
    g.beginPath();
    for (let i = 0; i <= 10; i++) {
        const x = 47 + (i * dw) / 10;
        g.moveTo(x, 0);
        g.lineTo(x, dh);
    }
    for (let i = 0; i <= lanes; i++) {
        const y = (dh * i) / lanes;
        g.moveTo(47, y);
        g.lineTo(w - 10, y);
    }
    g.stroke();
    g.fillStyle = "#8fa7c3";
    g.font = "12px monospace";
    g.textBaseline = "middle";
    return { g, w: dw, h: dh };
}
let temperatures = [],
    samples = [],
    collect = false,
    paused = false,
    led = 0,
    scope = null,
    pinList = [],
    pwm = [];
function plot(id, rows) {
    const view = chart(id);
    if (!view) return;
    const { g, w, h } = view;
    const temp = id === "trend";
    const mid = temp && rows.length ? Math.round(rows.at(-1).data[0].Celsius / 5) * 5 : 25;
    const top = temp ? mid + 10 : num("adcRef") / 1000,
        span = temp ? 20 : top;
    for (let i = 0; i <= 4; i++)
        g.fillText((top - (span * i) / 4).toFixed(temp ? 0 : 2), 7, (h * i) / 4);
    if (!rows.length) return;
    rows[0].data.forEach((s, i) => {
        const color = palette[i % palette.length];
        g.strokeStyle = color;
        g.lineWidth = 2;
        g.beginPath();
        let x = 0,
            y = 0;
        rows.forEach((r, j) => {
            x = 47 + (w * (90 - rows.length + j)) / 89;
            y = h * (temp ? (top - r.data[i].Celsius) / span : 1 - r.data[i].Code / 4095);
            if (!j) g.moveTo(x, y);
            else g.lineTo(x, y);
        });
        g.stroke();
        g.fillStyle = color;
        g.beginPath();
        g.arc(x, y, 3, 0, Math.PI * 2);
        g.fill();
    });
}
function showBoard(s) {
    led = s.LED;
    if (page === "analog") {
        const pin = pinList.find((p) => p.Name === "P014");
        if (pin && ["input", "dac"].includes(pin.Mode)) {
            pin.Mode = s.DAC === 65535 ? "input" : "dac";
            planADC();
        }
    }
    [...el("lights").children].forEach((b, i) =>
        b.setAttribute("aria-pressed", String(!!(s.LEDRead & (1 << i)))),
    );
    document
        .querySelectorAll(".keys kbd")
        .forEach((b, i) => b.classList.toggle("down", !!(s.Keys & (1 << i))));
    put("ring", s.BeepHold ? "持续鸣响中" : s.Buzzer ? "鸣响中 · " + s.BeepMS + " ms" : "静音");
    put("dacState", s.DAC === 65535 ? "当前已释放" : "输出中 · " + s.DAC + " / 4095");
}
async function signal(o) {
    showBoard(await lab("board", o));
}
[...el("lights").children].forEach(
    (b, i) => (b.onclick = () => perform(() => signal({ LED: led ^ (1 << i) }), b)),
);
bind("dark", () => signal({ LED: 0 }));
bind("beep", () => signal({ BeepMS: num("duration") }));
bind("beepHold", () => signal({ BeepHold: true }));
bind("mute", () => signal({ BeepMS: 0 }));
el("pause").onclick = () => {
    paused = !paused;
    put("pause", paused ? "继续" : "暂停");
};
el("memmore").onclick = () => el("memory").click();
async function panel() {
    const record = await lab("adcStatus");
    if (record.Running) {
        put("dieTemp", "—");
        put("counts", record.Pin + " 记录中 · " + record.Saved + " 点已保存");
        return;
    }
    const t = await lab("temperature", { ReferenceMV: num("adcRef") });
    temperatures.push({ data: [t] });
    if (temperatures.length > 90) temperatures.shift();
    put("dieTemp", t.Celsius.toFixed(1));
    put("counts", "供电约 " + (t.EstimatedVCCMV / 1000).toFixed(2) + " V · 内参估算");
    plot("trend", temperatures);
}
async function resources() {
    const m = await api("memory"),
        can = await api("status"),
        ports = await api("ttl/list");
    put("free", m.FreeBytes.toLocaleString());
    el("heap").max = m.HeapBytes;
    el("heap").value = m.HeapBytes - m.FreeBytes;
    put(
        "heapInfo",
        "总计 " +
            m.HeapBytes.toLocaleString() +
            " B · 最大连续块 " +
            m.LargestFreeBytes.toLocaleString() +
            " B",
    );
    const list = el("resources");
    function resource(name, href, detail, status, on) {
        const a = node("a", "");
        a.href = href;
        a.append(
            node("b", name),
            node("small", detail),
            node("span", status, on ? "good" : ""),
            node("i", "→"),
        );
        return a;
    }
    list.replaceChildren(
        resource(
            "CAN",
            "/can.html",
            can.Running ? m.CANBytes / 24 + " 帧实时队列" : "CAN0",
            can.Running ? "运行中" : "空闲",
            can.Running,
        ),
        ...ports.map((s) => {
            const rs = s.Kind === "rs485",
                pins = [s.Lines === "rx" ? "" : s.TXPin, s.Lines === "tx" ? "" : s.RXPin].filter(
                    Boolean,
                );
            return resource(
                "SCI" + s.SCI + (s.Running ? (rs ? " · RS-485" : " · TTL") : ""),
                rs
                    ? "/rs485.html"
                    : "/rs485.html?port=ttl#r" +
                          (s.Running ? s.Route : { 0: 0, 3: 2, 9: 1 }[s.SCI]),
                s.Running
                    ? rs
                        ? "P602 / P601"
                        : pins.join(" / ")
                    : { 0: "PMOD2", 3: "U11", 9: "PMOD1 / 485" }[s.SCI],
                s.Running ? s.Baud + " baud" : "空闲",
                s.Running,
            );
        }),
    );
}

const pinLabel = (p) => p.Name + " · " + p.Pin;
function pinOptions() {
    return pinList.map((p) => [
        p.Name,
        pinLabel(p) + (p.Mode !== "input" ? " · " + p.Mode : ""),
        p.Mode !== "input",
    ]);
}
// 原选择被其它窗口占用时保留名字并禁用执行, 不自动切到另一根脚.
function interlock() {
    function checkGroup(ids, buttons) {
        const selected = ids.map(val);
        let valid = true;
        ids.forEach((id, i) => {
            const menu = el(id);
            for (const o of menu.options) {
                const pin = pinList.find((p) => p.Name === o.value);
                o.disabled =
                    !!pin &&
                    (pin.Mode !== "input" || selected.some((v, j) => j !== i && v === o.value));
            }
            if (menu.selectedOptions[0]?.disabled) valid = false;
        });
        for (const id of buttons) el(id).disabled = !valid;
    }
    checkGroup(["clock", "mosi", "miso", "cs"], ["exchange"]);
    checkGroup(["scl", "sda"], ["scan", "transfer"]);
    el("startPwm").disabled =
        !el("pwmPin").selectedOptions[0] || el("pwmPin").selectedOptions[0].disabled;
    el("addPWM").disabled = el("startPwm").disabled;
    el("acquire").disabled = !!el("patternPin").selectedOptions[0]?.disabled;
}
for (const id of ["pwmPin", "clock", "mosi", "miso", "cs", "scl", "sda", "patternPin"]) {
    el(id).addEventListener("change", interlock);
}
function setupPins(initial) {
    if (["analog", "trendADC", "dac"].includes(page)) setupAnalog(initial);
    if (page === "pwm") {
        const options = [];
        for (const p of pinList) {
            const m = p.Functions.match(/GTIOC([1-9])([AB])/);
            if (!m || m[1] === "6") continue;
            const other = [...pwm, ...queuePWM].find(
                (r) => routePWM(r.Pin) === m[0] && r.Pin !== p.Name,
            );
            const blocked =
                timerFor(p.Name) === meterTimer || other || !["input", "pwm"].includes(p.Mode);
            options.push([
                p.Name,
                pinLabel(p) + " · GPT" + m[1] + m[2] + (blocked ? " · 占用" : ""),
                !!blocked,
            ]);
        }
        select("pwmPin", options, initial ? "P101" : undefined);
    }
    const options = pinOptions();
    for (const [id, pin] of Object.entries({
        clock: "P102",
        cs: "P103",
        mosi: "P101",
        miso: "P100",
        scl: "P408",
        sda: "P409",
        patternPin: "",
    })) {
        const empty = id === "cs" ? [["", "无片选"]] : id === "patternPin" ? [["", "仅采集"]] : [];
        select(id, [...empty, ...options], initial ? pin : undefined);
    }
    const banks = [...new Set(pinList.map((p) => p.Name[1]))].sort();
    select(
        "port",
        banks.map((v) => [v, "PORT " + v]),
        initial ? "1" : undefined,
    );
    interlock();
    channels(!initial);
    updatePattern();
}
function channels(keep = false) {
    const old = keep ? checked("channels") : [];
    const pins = pinList.filter((p) => p.Name[1] === val("port"));
    el("channels").replaceChildren(
        ...pins.map((p, i) =>
            check(
                p.Name,
                pinLabel(p),
                old.length ? old.includes(p.Name) : val("port") === "1" ? p.Name === "P100" : !i,
            ),
        ),
    );
}
function resetADC() {
    samples = [];
    el("values").replaceChildren();
    plot("analogWave", samples);
}
let lastSlow = 0;
el("slowRef").onchange = () => {
    el("adcRef").value = val("slowRef");
    resetADC();
    volts();
};
async function sample() {
    lastSlow = Date.now();
    const Pins = checked("inputs");
    if (!Pins.length) throw Error("请先勾选采样脚");
    const data = await lab("adc", { Pins, ReferenceMV: num("adcRef") });
    if (Pins.join() !== checked("inputs").join()) return;
    samples.push({ ms: Date.now(), data });
    if (samples.length > 90) samples.shift();
    plot("analogWave", samples);
    el("values").replaceChildren(
        ...data.map((r, i) => {
            const txt = node(
                "span",
                adcLabel(r.Pin) + " · " + (r.MV / 1000).toFixed(3) + " V · " + r.Code,
            );
            txt.style.color = palette[i % palette.length];
            return txt;
        }),
    );
}
bind("once", sample);
function sampling(on) {
    collect = on;
    put("sample", on ? "停止采样" : "连续采样");
}
el("sample").onclick = () => sampling(!collect);
el("csv").onclick = () => {
    if (samples.length)
        csv("analog", [
            ["time_ms", ...samples[0].data.map((x) => x.Pin + "_mV")],
            ...samples.map((x) => [x.ms, ...x.data.map((y) => y.MV)]),
        ]);
};
function volts() {
    put("voltage", ((num("code") * num("adcRef")) / 1000 / 4096).toFixed(3));
}
el("code").oninput = () => {
    el("slider").value = val("code");
    volts();
};
el("slider").oninput = () => {
    el("code").value = val("slider");
    volts();
};
volts();
bind("drive", async () => {
    await lab("dac", { Code: num("code") });
    await signal();
});
bind("release", async () => {
    await lab("dacOff");
    await signal();
});

// 自定义值和三种示例都走同一个硬件波形表, 更新速率除以点数才是周期频率.
function waveValues() {
    return val("wavePoints")
        .trim()
        .split(/[\s,，]+/)
        .map(Number);
}
function waveHint() {
    const n = waveValues().length;
    put(
        "waveHint",
        n +
            " 点 · 请求频率 " +
            (num("sampleRate") / n).toFixed(3) +
            " Hz · 持续播放至手动停止或复位",
    );
}
el("shape").onchange = () => {
    const shape = val("shape");
    if (shape === "custom") return;
    el("wavePoints").value = Array.from({ length: 32 }, (_, i) => {
        const phase = i / 32;
        const v =
            shape === "sine"
                ? Math.sin(2 * Math.PI * phase)
                : shape === "triangle"
                  ? 1 - 4 * Math.abs(phase - 0.5)
                  : Math.floor(phase * 8) / 3.5 - 1;
        return Math.round(2048 + 1320 * v);
    }).join(" ");
    waveHint();
};
el("shape").onchange();
el("wavePoints").oninput = () => {
    el("shape").value = "custom";
    waveHint();
};
el("sampleRate").oninput = waveHint;
function waveState(w) {
    put("waveState", w.Running ? w.Frequency.toFixed(3) + " Hz · " + w.Points + " 点" : "已停止");
    playing = w.Running;
    planADC();
    if (w.Running) put("dacState", "正在播放波形，停止后可输出固定电压。");
}
bind("wavePlay", async () => {
    const Values = waveValues();
    if (!Values.every((v) => Number.isInteger(v) && v >= 0 && v <= 4095))
        throw Error("波形点需要 0 到 4095 之间的整数");
    const state = await lab("wave", { Hz: num("sampleRate"), Values });
    await signal();
    adcMemory = await api("memory");
    waveState(state);
});
bind("waveEnd", async () => {
    waveState(await lab("waveStop"));
    adcMemory = await api("memory");
    await signal();
});

const queuePWM = [];
let meterTimer = null;
const routePWM = (pin) =>
    pinList.find((p) => p.Name === pin)?.Functions.match(/GTIOC([1-9])([AB])/)?.[0];
function renderPWM() {
    el("clearPWM").disabled = !queuePWM.length;
    el("stopPWM").disabled = !pwm.length;
    // 从其它页面切回来时, 之前加入组合的脚可能已切换到串口或 GPIO.
    const lines = queuePWM.map((v, i) =>
        line(
            pwmPinText(v.Pin),
            v.Hz + " Hz · " + v.Duty / 10 + " %",
            button("移除", () => {
                queuePWM.splice(i, 1);
                setupPins(false);
                renderPWM();
            }),
        ),
    );
    let blocked = false;
    for (const v of queuePWM) {
        const mode = pinList.find((p) => p.Name === v.Pin)?.Mode;
        const alias = pwm.find((p) => p.Pin !== v.Pin && routePWM(v.Pin) === routePWM(p.Pin));
        if (!["input", "pwm"].includes(mode) || alias || timerFor(v.Pin) === meterTimer) {
            lines.push(
                node(
                    "small",
                    v.Pin +
                        " 与 " +
                        (timerFor(v.Pin) === meterTimer ? "输入捕获" : (alias?.Pin ?? mode)) +
                        " 冲突，请先释放或移除。",
                    "error",
                ),
            );
            blocked = true;
        }
    }
    el("syncPWM").disabled = blocked || !queuePWM.length;
    el("pwmPlan").replaceChildren(...lines);
}

function pwmPinText(name) {
    const p = pinList.find((p) => p.Name === name);
    return p ? p.Pin + " · " + name + " · " + routePWM(name).replace("GTIOC", "GPT") : name;
}
bind("addPWM", () => {
    const v = { Pin: val("pwmPin"), Hz: num("freq"), Duty: Math.round(num("ratio") * 10) };
    if (
        el("startPwm").disabled ||
        !Number.isInteger(v.Hz) ||
        v.Hz < 1 ||
        v.Hz > 1000000 ||
        v.Duty < 1 ||
        v.Duty > 999
    )
        throw Error("请检查引脚、频率和占空比");
    const id = routePWM(v.Pin);
    if (
        queuePWM.some(
            (x) =>
                x.Pin !== v.Pin &&
                routePWM(x.Pin).slice(0, -1) === id.slice(0, -1) &&
                x.Hz !== v.Hz,
        )
    )
        throw Error("同一 GPT 的 A/B 需要相同频率");
    const i = queuePWM.findIndex((x) => x.Pin === v.Pin);
    if (i < 0) queuePWM.push(v);
    else queuePWM[i] = v;
    setupPins(false);
    renderPWM();
});
bind("clearPWM", () => {
    queuePWM.length = 0;
    setupPins(false);
    renderPWM();
});
bind("syncPWM", async () => {
    await lab("pwmGroup", { Outputs: queuePWM });
    queuePWM.length = 0;
    await refresh();
});
bind("stopPWM", async () => {
    await lab("pwmGroup", { Outputs: pwm.map((v) => ({ Pin: v.Pin, Stop: true })) });
    await refresh();
});
async function showPWM() {
    pwm = await lab("pwmList");
    renderPWM();
    const children = pwm.map((v) =>
        line(
            pwmPinText(v.Pin),
            v.Hz + " Hz · " + v.Duty / 10 + " %",
            button("停止", async () => {
                await lab("pwmOff", { Pin: v.Pin });
                await refresh();
            }),
        ),
    );
    el("outputs").replaceChildren(
        ...(children.length ? children : [node("p", "当前没有输出。", "empty")]),
    );
}
bind("startPwm", async () => {
    await lab("pwm", { Pin: val("pwmPin"), Hz: num("freq"), Duty: Math.round(num("ratio") * 10) });
    await refresh();
});

function updatePattern() {
    const play = !!val("patternPin");
    el("length").disabled = play;
    el("patternBlock").hidden = !play;
    const n = play ? val("scopeBits").trim().length + 1 : num("length");
    put(
        "cost",
        n +
            " 点 · 约 " +
            ((1000 * n) / Math.max(num("rate"), 1)).toFixed(2) +
            " ms · 缓冲约 " +
            (56 + n * (play ? 6 : 2)) +
            " B",
    );
}
el("patternPin").onchange = updatePattern;
el("port").onchange = () => channels();
for (const id of ["scopeBits", "length", "rate"]) el(id).oninput = updatePattern;
function drawScope() {
    if (!scope) return;
    const rows = scope.Channels;
    const { g, w, h } = chart("trace", rows.length);
    const lane = h / rows.length;
    rows.forEach((r, k) => {
        g.fillStyle = palette[k % palette.length];
        g.fillText(r.Pin, 5, lane * (k + 0.5));
        g.strokeStyle = g.fillStyle;
        g.lineWidth = 1.6;
        g.beginPath();
        for (let i = 0; i < r.Bits.length; i++) {
            const y = lane * (k + (r.Bits[i] === "1" ? 0.21 : 0.79));
            const x = (w * i) / scope.Samples + 47;
            if (!i) g.moveTo(x, y);
            else g.lineTo(x, y);
            g.lineTo(x + w / scope.Samples, y);
        }
        g.stroke();
    });
}
el("trace").onpointermove = (e) => {
    if (!scope) return;
    const i = Math.max(
        0,
        Math.min(
            scope.Samples - 1,
            Math.floor(((e.offsetX - 47) * scope.Samples) / (el("trace").clientWidth - 57)),
        ),
    );
    put(
        "traceLabel",
        "#" +
            i +
            " · " +
            ((1e6 * i) / scope.Hz).toFixed(2) +
            " µs · " +
            scope.Channels.map((r) => r.Pin + "=" + r.Bits[i]).join("  "),
    );
};
bind("acquire", async () => {
    const a = {
        Pins: checked("channels"),
        Hz: num("rate"),
        Samples: num("length"),
        Drive: val("patternPin"),
    };
    if (a.Drive) a.Pattern = val("scopeBits").trim();
    put("acquire", "采集中…");
    try {
        scope = await lab("scope", a);
    } finally {
        put("acquire", "采集一次");
    }
    el("traceView").hidden = false;
    el("traceEmpty").hidden = true;
    el("scopeCSV").disabled = false;
    put("traceLabel", scope.Hz + " Hz · " + scope.Samples + " 点 · 移动指针查看时间");
    el("metrics").replaceChildren(
        ...scope.Channels.map((r) =>
            line(
                r.Pin + " · ↑ " + r.Rising,
                r.Frequency
                    ? r.Frequency.toFixed(2) +
                          " Hz · " +
                          r.Duty.toFixed(2) +
                          " % · 高 " +
                          r.HighUS.toFixed(2) +
                          " µs"
                    : "完整周期不足",
            ),
        ),
    );
    drawScope();
});
el("scopeCSV").onclick = () =>
    csv("digital", [
        ["time_us", ...scope.Channels.map((r) => r.Pin)],
        ...Array.from({ length: scope.Samples }, (_, i) => [
            (1e6 * i) / scope.Hz,
            ...scope.Channels.map((r) => r.Bits[i]),
        ]),
    ]);
function bus() {
    return { SCL: val("scl"), SDA: val("sda") };
}
bind("scan", async () => {
    const result = await lab("scan", bus());
    el("addresses").replaceChildren(
        ...result.Addresses.map((a) => button(a, () => (el("address").value = a.slice(2)))),
    );
    if (!result.Addresses.length) put("addresses", "没有设备应答");
});
bind("transfer", async () => {
    const a = {
        ...bus(),
        Address: parseInt(val("address"), 16),
        Read: num("read"),
        Data: val("wireData"),
    };
    const result = await lab("i2c", a);
    put("wireResult", result.ACK ? "ACK  " + result.Data : "NACK");
});
bind("exchange", async () => {
    const r = await lab("spi", {
        Clock: val("clock"),
        CS: val("cs"),
        MOSI: val("mosi"),
        MISO: val("miso"),
        Data: val("spiTX"),
        Mode: num("mode"),
        HalfUS: num("half"),
    });
    put("spiRX", "RX  " + r.Data);
});

const examples = {
    定时灯光提醒: {
        Trigger: "period",
        Interval: 500,
        Once: true,
        Actions: [
            { Op: "board", LED: 2 },
            { Op: "board", LED: 0, DelayMS: 500 },
        ],
    },
    "持续鸣响，按 KEY2 停止": {
        Trigger: "start",
        Actions: [
            { Op: "board", BeepHold: true },
            { Op: "waitUntil", Mode: "key", Pin: "P002" },
            { Op: "board", BeepMS: 0 },
        ],
    },
    "闪灯直到按 KEY2，KEY1 提前退出": {
        Trigger: "start",
        Actions: [
            { Op: "while", Mode: "released", Pin: "P002" },
            { Op: "if", Mode: "key", Pin: "P001" },
            { Op: "break" },
            { Op: "end" },
            { Op: "board", LED: 2 },
            { Op: "board", LED: 0, DelayMS: 100 },
            { Op: "end", DelayMS: 100 },
            { Op: "board", LED: 0 },
        ],
    },
    "等 CAN、485 和 GPIO 全部满足后亮绿灯": {
        Trigger: "start",
        Actions: [
            {
                Op: "waitUntil",
                Mode: "all",
                WindowMS: 0,
                Conditions: [
                    { Mode: "can", ID: "321", Prefix: "11 22" },
                    { Mode: "rs485", Prefix: "01 03" },
                    { Mode: "high", Pin: "P003" },
                ],
            },
            { Op: "board", LED: 4 },
        ],
    },
    "等 TTL 应答或按 KEY2 结束": {
        Trigger: "start",
        Actions: [
            {
                Op: "wait",
                Mode: "any",
                TimeoutMS: 10000,
                Conditions: [
                    { Mode: "ttl", RXPin: "P100", Prefix: "55 AA" },
                    { Mode: "key", Pin: "P002" },
                ],
            },
            { Op: "board", LED: 2 },
        ],
    },
    "J10-15 外部电压越限": {
        Trigger: "above",
        Pin: "P003",
        Threshold: 3000,
        Interval: 500,
        Once: false,
        Actions: [{ Op: "board", LED: 1, BeepMS: 120 }],
    },
    "按 KEY2 触发脉冲": {
        Trigger: "key",
        Pin: "P002",
        Interval: 100,
        Actions: [{ Op: "gpio", Pin: "P407", Mode: "high", MS: 100 }],
    },
    "TTL 前缀匹配": {
        Trigger: "ttl",
        RXPin: "P100",
        Prefix: "AA 55",
        Once: true,
        Actions: [{ Op: "board", LED: 4 }],
    },
    "CAN 转 485": {
        Trigger: "can",
        ID: "321",
        Interval: 50,
        Actions: [{ Op: "rs485", Data: "01 03 00 00 00 02", CRC: true }],
    },
    "485 转 CAN": {
        Trigger: "rs485",
        Prefix: "01 03",
        Actions: [{ Op: "can", Frame: "322#CAFE" }],
    },
    "数字输入触发 TTL": {
        Trigger: "high",
        Pin: "P003",
        Actions: [{ Op: "ttl", RXPin: "P408", Text: "OK" }],
    },
    电平分支与循环: {
        Trigger: "period",
        Interval: 100,
        Once: true,
        Actions: [
            { Op: "repeat", Times: 3 },
            { Op: "if", Mode: "high", Pin: "P003" },
            { Op: "board", LED: 2 },
            { Op: "else" },
            { Op: "board", LED: 4 },
            { Op: "end" },
            { Op: "board", LED: 0, DelayMS: 200 },
            { Op: "end", DelayMS: 200 },
        ],
    },
    "I²C 写入后更新状态": {
        Trigger: "i2cWrite",
        Prefix: "10 AA",
        Interval: 10,
        Actions: [{ Op: "regWrite", Offset: 18, Data: "FE DC" }],
    },
    "SPI 收到 66 后闪灯": {
        Trigger: "spiRx",
        Prefix: "66",
        Actions: [
            { Op: "board", LED: 1 },
            { Op: "board", LED: 0, DelayMS: 250 },
        ],
    },
    "DAC 阶梯": {
        Trigger: "period",
        Interval: 200,
        Once: true,
        Actions: [
            { Op: "dac", Code: 1024 },
            { Op: "dac", Code: 3072, DelayMS: 500 },
            { Op: "dacOff", DelayMS: 500 },
        ],
    },
};
const program = el("program");
function draft() {
    localStorage.setItem("lab-rule", program.value);
}
program.oninput = draft;
const ruleBlocks = blockEditor(program, true);
program.value =
    localStorage.getItem("lab-rule") ?? JSON.stringify(Object.values(examples)[0], null, 2);
for (const name of Object.keys(examples)) el("example").add(new Option(name, name));
el("example").onchange = () => {
    if (val("example")) {
        program.value = JSON.stringify(examples[val("example")], null, 2);
        draft();
        ruleBlocks.reload();
        el("example").value = "";
    }
};
select(
    "ruleSlot",
    Array.from({ length: 4 }, (_, i) => [i + 1, "#" + (i + 1)]),
);
function statusRule(s) {
    const labels = [
        "空闲",
        "定时",
        "高电平",
        "低电平",
        "ADC 上限",
        "ADC 下限",
        "按键",
        "CAN",
        "485",
        "TTL",
        "I²C 从机写入",
        "SPI 从机接收",
        "立即执行一次",
    ];
    el("ruleState").replaceChildren(
        line("条件", labels[s.Kind] + " · " + s.Bytes + " B"),
        line("完成 / 触发", s.Completed + " / " + s.Fires),
        line("合并的触发", s.Missed),
        line("执行步骤", s.Step),
        line("执行错误", ["无", "CRC", "参数", "顺序", "硬件", "忙或占用", "等待超时"][s.Error]),
    );
    if (s.Wait) {
        const w = s.Wait;
        const hits = Array.from({ length: w.Count }, (_, i) => i + 1).filter(
            (i) => w.Matched & (1 << (i - 1)),
        );
        el("ruleState").append(
            line(w.Mode === "any" ? "等待任一条件" : "等待全部条件", hits.length + " / " + w.Count),
            line("已命中编号", hits.join("、") || "暂无"),
            line("剩余时间", w.TimeoutMS ? w.RemainingMS + " ms" : "不限时"),
        );
    }
    el("arm").disabled = !!s.Kind;
    el("stopRule").disabled = !s.Kind;
}
let slots = [];
async function presets() {
    const initial = slots.length === 0;
    slots = await lab("presets");
    if (initial) {
        const next = slots.find((s) => s.Slot <= 4 && !s.Length && !s.Invalid);
        if (next) el("ruleSlot").value = next.Slot;
    }
    el("presets").replaceChildren(
        ...slots.map((s) => {
            const parts = [];
            if (s.Length)
                parts.push(
                    button("启动", async () =>
                        statusRule(await lab("presetRun", { Slot: s.Slot })),
                    ),
                );
            if (s.Length || s.Invalid)
                parts.push(
                    button("删除", async () => {
                        if (confirm("删除第 " + s.Slot + " 槽的内容？")) {
                            await lab("presetDelete", { Slot: s.Slot });
                            await presets();
                        }
                    }),
                );
            return line(
                "#" + s.Slot + "  " + (s.Name || (s.Invalid ? "未知格式" : "空")),
                s.Length ? s.Length + " B" : "",
                ...parts,
            );
        }),
    );
}
bind("arm", async () => {
    statusRule(await lab("arm", JSON.parse(program.value)));
    toast("已部署到板端，可关闭页面。");
});
bind("stopRule", async () => statusRule(await lab("disarm")));
bind("writeRule", async () => {
    const Slot = num("ruleSlot"),
        Name = val("ruleName");
    if (slots[Slot - 1]?.Length || slots[Slot - 1]?.Invalid)
        if (!confirm("覆盖第 " + Slot + " 槽的原有数据？")) return;
    await lab("presetSave", { ...JSON.parse(program.value), Slot, Name });
    await presets();
    toast("规则已写入 Data Flash");
});
el("toESP").onclick = () => {
    blankFile();
    el("text").value = program.value;
    el("fileName").value = "rule.json";
    location.hash = "files";
};

const labels = {
    can: "CAN 参数与队列深度",
    rs485: "RS-485 接线参数",
    ttl: "已开启的 TTL 端口",
    led: "三颗指示灯",
};
async function profile() {
    const v = await lab("profile");
    el("keep").replaceChildren(
        ...Object.keys(labels).map((k) => check(k, labels[k], v.Keep.includes(k))),
    );
    put("version", "版本 " + v.Version);
    const list = [];
    if (v.CAN)
        list.push(line("CAN", v.CAN.Rate + " kbit/s · " + v.CAN.Depth + " 帧 · " + v.CAN.Mode));
    for (const p of v.Ports.filter((x) => x.Running)) {
        const desc =
            p.Kind === "rs485"
                ? "RS-485"
                : p.Lines === "rx"
                  ? p.RXPin + " RX"
                  : p.Lines === "tx"
                    ? p.TXPin + " TX"
                    : p.TXPin + " / " + p.RXPin;
        list.push(line("SCI" + p.SCI + " · " + desc, p.Baud + " " + p.Bits + p.Parity + p.Stop));
    }
    if (v.Keep.includes("led"))
        list.push(
            line(
                "指示灯",
                ["红", "蓝", "绿"].filter((_, i) => v.LED & (1 << i)).join(" + ") || "全灭",
            ),
        );
    el("saved").replaceChildren(
        ...(list.length ? list : [node("p", "没有已保存的配置。", "empty")]),
    );
    put(
        "boot",
        v.BootError ? "上电读写 EEPROM 出错，状态码 " + v.BootError : "本次上电 EEPROM 正常",
    );
    el("restore").disabled = !list.length;
}
bind("saveProfile", async () => {
    await lab("save", { Keep: checked("keep") });
    await profile();
    toast("配置已保存，复位后通道需手动加载。");
});
bind("clear", async () => {
    if (confirm("确认清除已保存的配置？")) {
        await lab("clear");
        await profile();
        toast("已保存的配置已清除。");
    }
});
bind("restore", async () => {
    await lab("restore");
    toast("已手动加载配置");
});

// 按块轮换, 展示启动序号和相对时间, 板上没有校准过的实时时钟.
async function refreshHistory() {
    const { Minutes, Live: s, Capacity, Error: code } = await lab("runtime");
    el("minutes").value = Minutes;
    put(
        "bootCount",
        "第 " + s.Boot + " 次启动 · " + Math.floor(s.MS / 1000) + " 秒 · 空闲 " + s.Free + " B",
    );
    put(
        "historyNote",
        code === 5
            ? "采集或记录中，稍后再保存。"
            : code === 3
              ? "历史区有旧规则，请先处理保留的规则。"
              : code
                ? "快照错误 " + code
                : Minutes
                  ? "每 " + Minutes + " 分钟保存一次"
                  : "仅手动保存",
    );
    const rows = await lab("history");
    put("historyCount", rows.length + " / " + Capacity + " 条");
    el("historyRows").replaceChildren(
        ...[s, ...rows].map((r) => {
            const tr = node("tr", "");
            for (const value of [
                r.Sequence ? (r.Automatic ? "自动" : "手动") + " #" + r.Sequence : "当前",
                r.Boot,
                (r.MS / 1000).toFixed(1),
                r.Free + " / " + r.Minimum,
                r.CANRX + " / " + r.CANTX,
                r.RS485RX + " / " + r.RS485TX,
                r.TTLRX + " / " + r.TTLTX,
                r.CANLost + " / " + r.SerialLost,
            ])
                tr.append(node("td", value));
            return tr;
        }),
    );
}
bind("setMinutes", async () => {
    if (!el("minutes").reportValidity()) return;
    await lab("historyInterval", { Minutes: num("minutes") });
    await profile();
    await refreshHistory();
    toast("快照间隔已存入 EEPROM");
});
bind("checkpoint", async () => {
    await lab("checkpoint");
    await refreshHistory();
    toast("已写入 Data Flash");
});
bind("loadHistory", refreshHistory);
bind("clearHistory", async () => {
    if (!confirm("清除 Data Flash 的全部运行快照？启动次数、规则和采集记录会保留。")) return;
    await lab("historyClear");
    await refreshHistory();
});

let binary = null,
    files = [],
    listed = false;
let fileLimit = 766 * 4096;
function blankFile() {
    binary = null;
    el("text").readOnly = false;
    el("text").value = "";
    el("fileName").value = "test.json";
    put("fileNote", "可导入二进制或编辑文本，使用 / 分隔目录。");
}
function listFiles() {
    const filter = val("fileFilter").toLowerCase();
    el("listing").replaceChildren(
        ...files
            .filter((f) => f.Name.toLowerCase().includes(filter))
            .map((f) => {
                const b = button(f.Name, () => loadFile(f.Name));
                b.append(node("small", f.Length + " B"));
                return b;
            }),
    );
    if (!el("listing").children.length) put("listing", files.length ? "没有匹配文件" : "目录为空");
}
el("fileFilter").oninput = listFiles;
async function directory() {
    put("fileStat", "正在读取目录…");
    const d = await lab("fileSystem");
    files = d.Files;
    listed = true;
    fileLimit = d.Free;
    put(
        "fileStat",
        files.length +
            " 个文件 · 可用 " +
            d.Free / 1024 +
            " / " +
            d.Capacity / 1024 +
            " KiB · 目录剩余 " +
            d.DirectoryFree +
            " B",
    );
    listFiles();
}
function displayFile(name, data) {
    el("fileName").value = name;
    try {
        const s = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true }).decode(data);
        if (s.includes("\0") || s.includes("\r")) throw Error();
        binary = null;
        el("text").readOnly = false;
        el("text").value = s;
    } catch {
        binary = data;
        el("text").readOnly = true;
        el("text").value = Array.from(data.slice(0, 192), (b) =>
            b.toString(16).padStart(2, "0"),
        ).join(" ");
    }
    put(
        "fileNote",
        (binary ? "原始文件 · 前 192 字节只读预览" : "UTF-8 文本") + " · " + data.length + " B",
    );
}
function fileBytes() {
    return binary ?? new TextEncoder().encode(val("text"));
}
async function loadFile(Name = val("fileName")) {
    const r = await lab("fileLoad", { Name });
    displayFile(
        r.File.Name,
        Uint8Array.from(atob(r.Content), (v) => v.charCodeAt(0)),
    );
    toast("CRC 校验通过 · " + r.File.Length + " B");
}
bind("directory", directory);
bind("load", loadFile);
el("newFile").onclick = blankFile;
el("import").onclick = () => el("pick").click();
el("pick").onchange = () =>
    perform(async () => {
        const f = el("pick").files[0];
        if (f) {
            if (f.size > fileLimit) throw Error("剩余空间不足");
            displayFile(f.name, new Uint8Array(await f.arrayBuffer()));
        }
        el("pick").value = "";
    });
el("download").onclick = () => download(new Blob([fileBytes()]), val("fileName").split("/").pop());
bind("upload", async () => {
    const data = fileBytes(),
        Name = val("fileName");
    if (data.length > fileLimit) throw Error("剩余空间不足，覆盖也需要额外空间。");
    const Overwrite = files.some((f) => f.Name === Name);
    if (Overwrite && !confirm("覆盖 " + Name + " ？")) return;
    put("upload", "正在写入和校验…");
    try {
        // 每段长度为 3 的倍数, 拼起来只有最后一段有 Base64 填充.
        let Content = "";
        for (let i = 0; i < data.length; i += 24576)
            Content += btoa(String.fromCharCode(...data.subarray(i, i + 24576)));
        const r = await lab("fileSave", { Name, Content, Overwrite });
        await directory();
        toast("写入校验通过 · " + r.Length + " B");
    } finally {
        put("upload", "保存文件");
    }
});
bind("rename", async () => {
    const Name = val("fileName"),
        NewName = prompt("新路径", Name);
    if (!NewName || NewName === Name) return;
    await lab("fileRename", { Name, NewName });
    el("fileName").value = NewName;
    el("fileFilter").value = "";
    await directory();
    toast("已移动文件");
});
bind("delete", async () => {
    const Name = val("fileName");
    if (confirm("确认删除 " + Name + " ？")) {
        await lab("fileDelete", { Name });
        blankFile();
        await directory();
        toast("已删除文件");
    }
});
bind("openEditor", () => {
    const text = binary ? new TextDecoder().decode(binary) : val("text");
    if (!text.trim()) throw Error("请先读取文件或输入 JSON。");
    const v = JSON.parse(text);
    if (Array.isArray(v.Steps)) {
        sessionStorage.setItem("lab-import", text);
        location.href = "/bench.html#run";
    } else if (v.Trigger && v.Actions) {
        program.value = text;
        draft();
        location.hash = "rule";
    } else throw Error("需要包含 Steps 的流程或包含 Trigger 和 Actions 的规则");
});

let lastResource = 0;
async function refresh(initial = false) {
    const here = page;
    if (here === "board") {
        await signal();
        await panel();
        await resources();
        lastResource = Date.now();
        return;
    }
    if (here === "rule") {
        statusRule(await lab("rule"));
        await presets();
        await ruleBlocks.connect();
        return;
    }
    if (here === "files") {
        if (!initial || !listed) await directory();
        return;
    }
    if (here === "profile") {
        await profile();
        await refreshHistory();
        return;
    }
    pinList = (await api("gpio/list")).filter((p) => p.Mode !== "fixed" && p.Name !== "P200");
    if (page !== here) return;
    if (instrumentPages.includes(here)) return refreshInstrument(here);
    if (here === "pwm") {
        const capture = await lab("meterStatus");
        meterTimer = capture.Active ? timerFor(capture.Pin) : null;
        await showPWM();
    }
    if (page !== here) return;
    setupPins(initial);
    if (["analog", "trendADC", "dac"].includes(here)) {
        await signal();
        waveState(await lab("waveStatus"));
        await pollADC(true);
        if (here === "trendADC" && !adcActive && checked("inputs").length) await sample();
        if (here === "analog") drawAnalog();
    }
    if (here === "scope") drawScope();
}
async function change() {
    const id = ++rev;
    page = location.hash.slice(1);
    if (!document.querySelector("[data-tool][id='" + CSS.escape(page) + "']")) page = "board";
    for (const s of document.querySelectorAll("[data-tool]")) s.hidden = s.id !== page;
    document.title = "RA2L1 Toolkit · " + el(page).querySelector("h2").textContent;
    sampling(false);
    resetADC();
    toast();
    while (loading || busy) {
        await new Promise((r) => setTimeout(r, 35));
        if (id !== rev) return;
    }
    loading = true;
    try {
        await refresh(true);
    } catch (e) {
        toast(e.message, true);
    } finally {
        loading = false;
    }
}
el("sync").onclick = () => perform(() => refresh(), el("sync"));
window.addEventListener("hashchange", change);
window.addEventListener("resize", () => {
    if (page === "board") plot("trend", temperatures);
    if (page === "trendADC") plot("analogWave", samples);
    if (page === "analog") {
        drawAnalog();
    }
    if (page === "scope") drawScope();
    if (page === "pattern") genPreview();
});
setInterval(async () => {
    if (document.hidden || busy || loading) return;
    loading = true;
    try {
        if (page === "board" && !paused) {
            await signal();
            await panel();
            if (Date.now() - lastResource > 4000) {
                await resources();
                lastResource = Date.now();
            }
        } else if (["analog", "trendADC", "dac"].includes(page) && adcActive) await pollADC();
        else if (page === "trendADC" && collect && Date.now() - lastSlow >= num("slowPeriod") - 30)
            await sample();
        else if (instrumentPages.includes(page)) await pollInstrument(page);
        else if (page === "rule") statusRule(await lab("rule"));
    } catch (e) {
        sampling(false);
        toast(e.message, true);
    } finally {
        loading = false;
    }
}, 500);
initInstruments();
initAnalog();
change();
