"use strict";
const $ = (id) => document.getElementById(id);
const val = (id) => $(id).value;
const num = (id) => Number(val(id));
const text = (id, value) => ($(id).textContent = value);
const make = (tag, title = "", cls = "") => {
    const el = document.createElement(tag);
    el.textContent = title;
    el.className = cls;
    return el;
};
const digital = new URLSearchParams(location.search).get("mode") === "logic";
// 两个窗口可以分别保留上一次的接线, 首次打开时沿用独立仪器页的选择.
const archiveMode = digital && archiveURL();
const instrument = archiveMode ? "ra-logic-flash-v1" : digital ? "ra-logic-v1" : "ra-scope-v1";
const key = /^ra-pane-[0-3]$/.test(window.name) ? instrument + "-" + window.name : instrument;
const settings = [
    "logHz",
    "logLength",
    "logUnit",
    "flush",
    "readCount",
    "count",
    "rate",
    "ref",
    "division",
    "adaptive",
    "trigger",
    "threshold",
    "pre",
    "timeout",
    "levels",
    "decode",
    "mode",
    "baud",
    "uartFormat",
    "persist",
    "shade",
    "cursors",
    "cursorA",
    "cursorB",
    "minUS",
    "maxUS",
    "pulseLevel",
];
const fmt = (x, unit = "", digits = 2) =>
    Number.isFinite(x) ? Number(x.toFixed(digits)) + unit : "—";
const duration = (s) =>
    Math.abs(s) >= 1
        ? fmt(s, " s", 4)
        : Math.abs(s) >= 0.001
          ? fmt(s * 1000, " ms", 3)
          : fmt(s * 1e6, " µs", 3);
const frequency = (f) => (f >= 1000 ? fmt(f / 1000, " kHz", 4) : fmt(f, " Hz", 3));
const palette = [
    "#ffd166",
    "#5bd4ff",
    "#64e7b8",
    "#ff8eaa",
    "#b69bff",
    "#ffa575",
    "#ace45c",
    "#d1e0fa",
];
const color = (i) => palette[i % palette.length];
let memory = null,
    pins = [],
    config = [],
    frame = null,
    reference = null,
    historyFrames = [],
    running = false,
    sequence = 0,
    spectrumMode = false;
let viewport = { start: 0, span: 1 },
    readAbort;
let saved = {};
try {
    saved = JSON.parse(localStorage.getItem(key) || localStorage.getItem(instrument)) || {};
} catch {}
function store() {
    const values = {};
    for (const id of settings) values[id] = $(id).type === "checkbox" ? $(id).checked : val(id);
    localStorage.setItem(
        key,
        JSON.stringify({ values, config, bank: val("bank"), source: val("source") }),
    );
}
function note(msg = "") {
    $("message").hidden = !msg;
    text("message", msg);
}
function options() {
    return digital
        ? pins.filter((p) => p.Name[1] === val("bank")).sort((a, b) => a.Name.localeCompare(b.Name))
        : [
              ...pins.filter((p) => /\bAN\d+/.test(p.Functions)),
              { Name: "P000", Pin: "电位器", Mode: "input", Functions: "AN000" },
          ];
}
function locked(p) {
    return !digital && !["input", "dac"].includes(p.Mode);
}
function lane(pin) {
    return { pin, scale: 500, center: 1650 };
}
function choices(list, menu, preferred) {
    menu.replaceChildren(...list.map((v) => new Option(v, v)));
    if (list.includes(preferred)) menu.value = preferred;
}
function buildLanes(source = val("source")) {
    const available = options();
    $("lanes").replaceChildren();
    config.forEach((c, i) => {
        const card = make("div", "", "lane");
        card.style.setProperty("--lane", color(i));
        const bar = make("div", "", "row");
        const sel = make("select");
        sel.setAttribute("aria-label", "通道 " + (i + 1));
        for (const p of available) {
            const opt = new Option(
                [
                    p.Pin,
                    p.Name,
                    digital ? "" : p.Functions.match(/AN\d+/)?.[0],
                    p.Mode === "input" ? "" : pinModeLabels[p.Mode] || p.Mode,
                ]
                    .filter(Boolean)
                    .join(" · "),
                p.Name,
            );
            opt.disabled = locked(p) || config.some((v, j) => j !== i && v.pin === p.Name);
            sel.add(opt);
        }
        sel.value = c.pin;
        sel.onchange = () => {
            c.pin = sel.value;
            buildLanes();
        };
        const del = make("button", "×");
        del.title = "删除通道";
        del.disabled = config.length === 1;
        del.onclick = () => {
            config.splice(i, 1);
            buildLanes();
        };
        bar.append(make("b", "C" + (i + 1)), sel, del);
        card.append(bar);
        if (!digital) {
            const fields = make("div"),
                scale = make("select"),
                center = make("input");
            for (const mv of [5, 10, 20, 50, 100, 200, 500, 1000, 2000])
                scale.add(new Option(mv + " mV / 格", mv));
            scale.value = c.scale;
            scale.setAttribute("aria-label", "每格电压 " + (i + 1));
            center.type = "number";
            center.value = c.center;
            center.title = "中心电压 mV";
            center.setAttribute("aria-label", "中心电压 mV " + (i + 1));
            scale.onchange = () => {
                c.scale = Number(scale.value);
                store();
                draw();
            };
            center.oninput = () => {
                c.center = Number(center.value);
                store();
                draw();
            };
            fields.append(scale, center);
            card.append(fields);
        }
        $("lanes").append(card);
    });
    const names = config.map((c) => c.pin);
    const headers = names.filter((name) => name !== "P000");
    $("locate").hidden = !headers.length;
    $("locate").href = "/bench.html?pins=" + headers.join(",") + "#pins";
    choices(names, $("source"), source);
    $("add").disabled =
        names.length >= (digital ? 16 : 4) ||
        !available.some((p) => !locked(p) && !names.includes(p.Name));
    plan();
}
function decodeOptions() {
    const Decode = val("decode");
    if (Decode === "uart" || Decode === "modbus")
        return { Decode, Baud: num("baud"), UARTFormat: val("uartFormat") };
    if (Decode === "spi") return { Decode, Mode: num("mode") };
    return { Decode };
}

function planDecoder(maxRate) {
    const { Decode, Baud } = decodeOptions();
    const serial = Baud !== undefined;
    $("uartArgs").hidden = $("formatArgs").hidden = !serial;
    $("spiArgs").hidden = Decode !== "spi";
    const dht = "C1 接 DATA，建议用上升沿触发，抓主机释放总线后的响应。";
    text(
        "wiring",
        {
            uart: "C1 接 RX。自动估计需要至少一个单比特脉冲。",
            modbus: "C1 接收发器的逻辑侧 RX，不能直连 A/B。按空闲间隔分帧，检查 CRC。",
            spi: "C1 SCK，C2 MOSI，可选 C3 MISO、C4 低有效 CS。8 位 MSB 优先。",
            i2c: "C1 SCL，C2 SDA。7 位地址。",
            ps2: "C1 接 CLK，C2 接 DATA。仅解码键鼠发往主机的数据，注意转换到 3.3 V。",
            nec: "C1 接红外接收头的解调输出，低有效。建议下降沿触发。",
            dht11: dht,
            dht22: dht,
        }[Decode] || "按添加顺序分配协议线。采集后也可以选协议，直接解码当前波形。",
    );

    // 仅在主动套用时改下一帧的采样设置, 不动触发和已经保持的波形.
    const fast = ["ps2", "dht11", "dht22"].includes(Decode);
    let hz = 0;
    if (serial) hz = Math.min(maxRate, 8 * (Baud || 9600));
    if (Decode === "nec") hz = 16000;
    if (fast) hz = 100000;
    const apply = $("applyRate");
    apply.hidden = archiveMode || !hz || hz < 100 || (serial && Baud * 4 > maxRate);
    apply.disabled = running;
    apply.dataset.hz = hz;
    apply.textContent = "套用 " + hz.toLocaleString() + " S/s · 2048 点";

    let hint = "";
    if (archiveMode) {
        if (fast) hint = "长记录最高 5 kS/s，解码此协议请用短帧采集。";
        else if (Decode === "nec") hint = "NEC 长记录请选 5 kS/s。";
        else if (serial) hint = "长记录最高 5 kS/s，建议选 1200 baud 或更低。";
    } else if (fast && num("rate") < 80000) {
        hint = "采样率偏低，请至少选 80 kS/s。";
    } else if (Decode === "nec") {
        const after = val("trigger") ? 1 - num("pre") / 100 : 1;
        if (num("rate") < 5000) hint = "采样率偏低，请至少选 5 kS/s。";
        else if ((num("count") * after) / num("rate") < 0.068)
            hint = "整帧约需 68 ms。可降低采样率、增加点数或减少预触发。";
    } else if (serial && Baud * 4 > num("rate")) {
        hint = "每位至少需要 4 点，当前最多 " + Math.floor(num("rate") / 4) + " baud。";
    }
    $("decodeHint").hidden = !hint;
    text("decodeHint", hint);
}

function plan() {
    const trigger = val("trigger");
    $("triggerOptions").hidden = !trigger;
    $("match").hidden = trigger !== "match";
    $("source").disabled = running || !trigger || trigger === "match";
    const lanes = Math.max(1, config.length);
    const maxRate = digital ? (trigger ? 100000 : 200000) : Math.floor(100000 / lanes);
    const maxCount = digital ? 2048 : Math.floor(2048 / lanes);
    $("rate").max = maxRate;
    $("count").max = maxCount;
    if (num("count") > maxCount) $("count").value = maxCount;
    if ($("adaptive").checked && num("division"))
        $("rate").value = Math.min(
            maxRate,
            Math.max(100, Math.round(num("count") / (10 * num("division")))),
        );
    if (num("rate") > maxRate) $("rate").value = maxRate;
    if (digital) planDecoder(maxRate);
    text(
        "plan",
        "每路上限 " +
            maxRate.toLocaleString() +
            " S/s · " +
            maxCount +
            " 点 · 当前窗口 " +
            duration(num("count") / num("rate")),
    );
    // 内存快照只用于估算, 别的窗口可能刚释放资源, 以板上实际分配为准.
    const b = captureBudget(memory, num("count"), digital ? 1 : lanes, num("rate"), !!trigger);
    text(
        "budget",
        memory
            ? "预计占用 " +
                  b.allocation +
                  " B · 刷新时空闲 " +
                  memory.FreeBytes +
                  " B" +
                  (b.fits ? "" : " · 余量不足，建议减少点数或降低 CAN 队列深度")
            : "",
    );
    $("budget").classList.toggle("warn", !b.fits);
    if (memory && b.fits && memory.FreeBytes - b.allocation < 1300) {
        $("budget").append(" · 余量较小，建议避免同时启动其他仪器");
        $("budget").classList.add("warn");
    }
    const blocked = config.some((v) => !options().some((p) => p.Name === v.pin && !locked(p)));
    for (const id of ["run", "single", "auto"])
        $(id).disabled = blocked || !config.length || running;
    if (blocked) $("plan").append(" · 所选引脚有占用，请更换通道或释放后刷新");
    if (config.length) store();
    if (archiveMode) planLog();
}
function request(auto) {
    const a = { Pins: config.map((v) => v.pin), Hz: num("rate"), Samples: num("count") };
    if (!Number.isInteger(a.Samples) || a.Samples < 2 || !Number.isInteger(a.Hz) || a.Hz < 100)
        throw Error("采样率至少 100 Hz，每路至少 2 点");
    if (!digital) {
        a.Analyze = true;
        a.ReferenceMV = num("ref");
        if (a.ReferenceMV < 1800 || a.ReferenceMV > 5500)
            throw Error("请填写 1800 到 5500 mV 的参考电压");
    } else {
        Object.assign(a, decodeOptions());
    }
    if (!auto && val("trigger")) {
        a.Trigger = val("trigger");
        a.TriggerPin = val("source");
        a.PreTrigger = Math.floor((num("pre") * a.Samples) / 100);
        a.TimeoutMS = num("timeout");
        if (num("pre") < 0 || num("pre") > 99 || !a.TimeoutMS)
            throw Error("预触发为 0 到 99%，超时至少 1 ms");
        if (!digital) {
            if (num("threshold") < 0 || num("threshold") >= a.ReferenceMV)
                throw Error("阈值应在 0 和参考电压之间");
            a.Threshold = Math.min(4095, Math.round((num("threshold") * 4096) / a.ReferenceMV));
        }
        if (a.Trigger === "match") a.Levels = val("levels").trim();
    }
    return a;
}
function updateStats() {
    const table = make("table");
    const titles = ["通道", "频率", "周期", "占空比", "高脉宽"];
    if (!digital) titles.push("峰峰值", "有效值", "平均值", "频谱峰值");
    const head = table.createTHead().insertRow();
    for (const title of titles) head.append(make("th", title));
    frame.rows.forEach((r, i) => {
        const m = digital ? r : r.Measurements;
        const values = [
            r.Pin,
            frequency(m.Frequency),
            duration(1 / m.Frequency),
            fmt(m.Duty, " %"),
            duration(m.HighUS / 1e6),
        ];
        if (!digital)
            values.push(
                fmt(m.PeakToPeakMV, " mV"),
                fmt(m.RMSMV, " mV"),
                fmt(r.MeanMV, " mV"),
                frequency(r.Spectrum?.PeakHz),
            );
        const tr = table.createTBody().insertRow();
        for (const v of values) tr.insertCell().textContent = v;
        tr.cells[0].style.borderLeft = "3px solid " + color(i);
    });
    $("stats").replaceChildren(table);
}
function showSymbols(symbols) {
    const box = $("symbols");
    box.replaceChildren();
    for (const item of symbols.slice(0, 200)) {
        const b = make(
            "button",
            duration((item.Start + frame.offset - (frame.trigger ?? 0)) / frame.hz) +
                " · " +
                item.Text,
            item.Error ? "bad" : "",
        );
        b.onclick = () => {
            setView((item.Start + item.End) / 2, Math.max(24, (item.End - item.Start + 1) * 3));
            for (const [id, index] of [
                ["cursorA", item.Start],
                ["cursorB", item.End],
            ])
                $(id).value = (1000 * (index - viewport.start)) / viewport.span;
            $("cursors").checked = true;
            draw();
        };
        box.append(b);
    }
    if (symbols.length > 200) box.append(make("small", "仅显示前 200 条"));
}
// 切换协议只重新解释这一帧. 读入另一帧或连续切换几次时, 丢弃迟到的结果.
let decodeSequence = 0;
async function refreshDecode() {
    if (!frame || !digital) return;
    const current = frame;
    const id = ++decodeSequence;
    const options = decodeOptions();
    if (!options.Decode) {
        frame.decoded = null;
    } else {
        frame.decoded = { Warning: "正在解码…" };
        decoded();
        draw();
        let data;
        try {
            data = await boardAPI("lab/decode", {
                ...options,
                Hz: current.hz,
                Bits: current.rows.slice(0, 4).map((r) => r.Bits),
            });
        } catch (e) {
            data = { Warning: e.message };
        }
        if (current !== frame || id !== decodeSequence) return;
        frame.decoded = data;
    }
    decoded();
    draw();
}

function decoded() {
    if (!frame) return;
    const data = frame.decoded;
    text(
        "summary",
        data?.Warning ||
            (data
                ? (data.Baud ? (data.Estimated ? "估计 " : "") + data.Baud + " baud · " : "") +
                  (data.Symbols?.length ? data.Symbols.length + " 条" : "未找到完整数据")
                : "未开启解码"),
    );
    showSymbols(data?.Symbols || []);
}
function search() {
    if (!frame) return;
    const bits = frame.rows.find((r) => r.Pin === val("pulsePin"))?.Bits;
    if (!bits) return;
    const matches = [];
    let start = 0;
    for (let i = 1; i < bits.length; i++) {
        if (bits[i] === bits[start]) continue;
        // 忽略首尾截断的脉冲, 搜索只处理两端均有边沿的段.
        const us = ((i - start) * 1e6) / frame.hz;
        if (
            start &&
            (!val("pulseLevel") || bits[start] === val("pulseLevel")) &&
            us >= num("minUS") &&
            (!val("maxUS") || us <= num("maxUS"))
        ) {
            matches.push({
                Start: start,
                End: i,
                Text: (bits[start] === "1" ? "高 " : "低 ") + fmt(us, " µs", 3),
            });
        }
        start = i;
    }
    text("summary", matches.length + " 个脉冲");
    showSymbols(matches);
}
function fit() {
    if (!frame) return;
    const n = spectrumMode ? frame.rows[0].Spectrum?.MV.length || 0 : frame.count;
    viewport = { start: 0, span: Math.max(1, n - 1) };
    if (!spectrumMode && num("division"))
        setView(frame.trigger ?? (n - 1) / 2, num("division") * frame.hz * 10);
    draw();
}
function showFrame(data, a, elapsed, auto) {
    const rows = data.Channels || [data],
        count = a.Samples;
    const signature = JSON.stringify([
        a.Pins,
        count,
        data.Hz,
        a.ReferenceMV,
        data.Session,
        data.Offset,
    ]);
    if (frame?.signature !== signature) {
        historyFrames = [];
        reference = null;
    }
    if (frame && frame.signature === signature && $("persist").checked)
        historyFrames = [frame, ...historyFrames.slice(0, 6)];
    const same =
        frame?.signature === signature &&
        frame.trigger === (data.TriggerIndex ?? rows[0].TriggerIndex);
    frame = {
        offset: data.Offset || 0,
        rows,
        count,
        hz: data.Hz,
        trigger: data.TriggerIndex ?? rows[0].TriggerIndex,
        threshold: a.Trigger ? num("threshold") : null,
        source: a.TriggerPin,
        signature,
        decoded: data.Decoded,
    };
    $("fftTab").disabled = !rows[0].Spectrum;
    if (spectrumMode && !rows[0].Spectrum) changeDomain(false);
    $("placeholder").hidden = true;
    $("csv").disabled = $("vcd").disabled = false;
    if (auto) {
        if (!digital) {
            for (const [i, r] of rows.entries()) {
                config[i].center = Math.round((r.MinMV + r.MaxMV) / 2);
                config[i].scale =
                    [5, 10, 20, 50, 100, 200, 500, 1000, 2000].find(
                        (v) => v * 6 >= r.MaxMV - r.MinMV,
                    ) || 2000;
            }
            buildLanes();
        }
        if (spectrumMode) changeDomain(false);
        const f = digital ? rows[0].Frequency : rows[0].Measurements.Frequency;
        $("division").value = "0";
        fit();
        store();
        if (f) setView(frame.trigger ?? (count - 1) / 2, (4 * frame.hz) / f);
    } else if (!same) fit();
    text("actual", data.Hz.toLocaleString() + " S/s · " + count + " 点/路");
    text("refresh", fmt(elapsed, " ms", 0) + " / 帧");
    updateStats();
    if (digital) {
        choices(
            rows.map((r) => r.Pin),
            $("pulsePin"),
            val("pulsePin"),
        );
        // 在途的采集与回读仍按发起时的选项返回.
        if (Object.entries(decodeOptions()).some(([k, v]) => a[k] !== v)) refreshDecode();
        else decoded();
    }
    draw();
}
function state(enabled, auto = false) {
    running = enabled;
    $("sync").disabled = enabled;
    // 保留量程和时基操作, 一帧采集时不能中途换线.
    for (const el of document.querySelectorAll(
        "#lanes .row select,#lanes button,#bank,#add,#trigger,#source,#threshold,#match input,#pre,#timeout,#ref",
    ))
        el.disabled = enabled;
    if (!enabled) buildLanes();

    if (!frame) {
        const armed = !auto && val("trigger");
        text("emptyTitle", enabled ? (armed ? "触发采集中" : "正在采集") : "等待采集");
        text(
            "emptyHint",
            enabled
                ? "采样窗口 " +
                      duration(num("count") / num("rate")) +
                      (armed ? " · 触发超时 " + val("timeout") + " ms" : "")
                : "选择接线后点击「单次」或「运行」",
        );
    }
    $("state").classList.toggle("active", enabled);
    text("state", enabled ? "采集中" : frame ? "已保持" : "已停止");
    $("stop").disabled = !enabled;
    plan();
}
async function acquire(repeat = false, auto = false) {
    if (running) return;
    const id = ++sequence;
    state(true, auto);
    note();
    try {
        do {
            const a = request(auto);
            const start = performance.now();
            readAbort = new AbortController();
            const data = await boardAPI(
                "lab/" + (digital ? "scope" : "adcCapture"),
                a,
                readAbort.signal,
            );
            if (id !== sequence) break;
            showFrame(data, a, performance.now() - start, auto);
            if (repeat) await new Promise((r) => setTimeout(r, 35));
        } while (repeat && sequence === id && !document.hidden);
    } catch (e) {
        if (id === sequence) note(e.message);
    } finally {
        if (id === sequence) state(false);
    }
}
function stop() {
    sequence++;
    readAbort?.abort();
    state(false);
}
function changeDomain(freq) {
    spectrumMode = freq;
    $("timeTab").setAttribute("aria-pressed", String(!freq));
    $("fftTab").setAttribute("aria-pressed", String(freq));
    fit();
}
function exportData(asVCD) {
    if (!frame) return;
    const { rows, hz, count } = frame;
    const lines = [];
    if (asVCD) {
        lines.push(
            "$timescale 1ns $end",
            "$scope module ra2l1 $end",
            ...rows.map((v, i) => "$var wire 1 p" + i + " " + v.Pin + " $end"),
            "$upscope $end",
            "$enddefinitions $end",
        );
        for (let i = 0; i < count; i++) {
            const changes = rows.flatMap((v, j) =>
                i && v.Bits[i] === v.Bits[i - 1] ? [] : [v.Bits[i] + "p" + j],
            );
            if (changes.length) lines.push("#" + Math.floor((i * 1e9) / hz), ...changes);
        }
        lines.push("#" + Math.floor((count * 1e9) / hz));
    } else {
        lines.push(["time_s", ...rows.map((r) => r.Pin + (digital ? "" : "_mV"))].join(","));
        for (let i = 0; i < count; i++)
            lines.push(
                [
                    (i + frame.offset) / hz,
                    ...rows.map((r) =>
                        digital ? r.Bits[i] : ((r.Codes[i] * r.ReferenceMV) / 4096).toFixed(4),
                    ),
                ].join(","),
            );
    }
    const a = make("a");
    a.href = URL.createObjectURL(new Blob([lines.join("\n") + "\n"], { type: "text/plain" }));
    a.download = "RA2L1-" + Date.now() + (asVCD ? ".vcd" : ".csv");
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1500);
}
async function connect() {
    try {
        const raw = await boardAPI("gpio/list", {});
        memory = await boardAPI("memory", {});
        pins = raw.filter((p) => p.Mode !== "fixed" && p.Name !== "P200");
        choices(
            [...new Set(pins.map((p) => p.Name[1]))].sort(),
            $("bank"),
            val("bank") || saved.bank || "1",
        );
        const choicesNow = options();
        config = (config.length ? config : saved.config || []).filter((c) =>
            choicesNow.some((p) => p.Name === c.pin),
        );
        if (!config.length)
            config = (
                digital ? choicesNow.slice(0, 2) : choicesNow.filter((p) => p.Name === "P003")
            ).map((p) => lane(p.Name));
        buildLanes(val("source") || saved.source);
        text("link", "已连接");
        $("link").classList.add("good");
        note();
        draw();
        if (archiveMode) await syncArchive();
    } catch (e) {
        note(e.message);
    }
}
function init() {
    document.body.classList.toggle("logic", digital);
    if (digital) {
        text("title", "逻辑分析仪");
        document.title = "RA2L1 Toolkit · 逻辑分析仪";
        $("trigger").add(new Option("电平组合", "match"));
        $("rate").value = 100000;
    }
    for (const u of [
        1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000,
        500000, 1000000, 2000000,
    ]) {
        $("division").add(new Option(duration(u / 1e6), u / 1e6));
    }
    for (const id of settings) {
        const v = saved.values?.[id],
            input = $(id);
        if (v !== undefined) {
            if (input.type === "checkbox") input.checked = v;
            else input.value = v;
        }
        input.onchange = () => {
            plan();
            if (["decode", "mode", "baud", "uartFormat"].includes(id)) refreshDecode();
            if (id === "division") fit();
            if (id === "persist") historyFrames = [];
            draw();
        };
    }
    $("source").onchange = store;
    $("bank").onchange = () => {
        config = options()
            .slice(0, 2)
            .map((p) => lane(p.Name));
        buildLanes();
    };
    $("add").onclick = () => {
        const p = options().find((p) => !locked(p) && config.every((c) => c.pin !== p.Name));
        if (p) config.push(lane(p.Name));
        buildLanes();
    };
    $("sync").onclick = () => {
        if (!running) connect();
    };
    $("run").onclick = () => acquire(true);
    $("stop").onclick = stop;
    $("single").onclick = () => acquire();
    $("auto").onclick = () => acquire(false, true);
    $("hold").onclick = () => {
        reference = frame;
        draw();
    };
    $("clearRef").onclick = () => {
        reference = null;
        historyFrames = [];
        draw();
    };
    $("fftTab").disabled = true;
    $("fftTab").onclick = () => changeDomain(true);
    $("timeTab").onclick = () => changeDomain(false);
    $("fit").onclick = () => {
        $("division").value = "0";
        fit();
        store();
    };
    $("zoomIn").onclick = () => zoom(0.5, 0.5);
    $("zoomOut").onclick = () => zoom(2, 0.5);
    $("full").onclick = () =>
        document.fullscreenElement ? document.exitFullscreen() : $("studio").requestFullscreen();
    document.onfullscreenchange = () =>
        text("full", document.fullscreenElement ? "退出全屏" : "全屏");
    $("resetCursors").onclick = () => {
        $("cursorA").value = 250;
        $("cursorB").value = 750;
        store();
        draw();
    };
    for (const id of ["cursorA", "cursorB"]) $(id).oninput = draw;
    $("search").onclick = search;
    $("showDecoded").onclick = decoded;
    $("applyRate").onclick = () => {
        $("adaptive").checked = false;
        $("division").value = "0";
        $("count").value = 2048;
        $("rate").value = $("applyRate").dataset.hz;
        plan();
        fit();
    };
    $("csv").onclick = () => exportData(false);
    $("vcd").onclick = () => exportData(true);
    if (archiveMode) setupArchive();
    setupPlot();
    connect();
}
init();
