"use strict";

// 同时显示丝印, 单片机端口和 ADC 通道, 不用对着三张表找线.
let adcActive = false,
    adcLog = null,
    adcData = null,
    adcStopExport = false;
let adcMemory = null,
    playing = false;
function adcLabel(pin) {
    if (pin === "P000") return "板载电位器 · P000 · AN000";
    const p = pinList.find((x) => x.Name === pin);
    return p ? p.Pin + " · " + pin + " · " + p.Functions.match(/AN\d+/)?.[0] : pin;
}
function setupAnalog(initial) {
    const old = checked("inputs");
    const inputs = pinList.filter((p) => /\bAN\d+/.test(p.Functions));
    const options = inputs.map((p) => [
        p.Name,
        adcLabel(p.Name),
        !["input", "dac"].includes(p.Mode),
    ]);
    options.push(["P000", adcLabel("P000"), false]);
    select("adcPin", options, initial ? "P003" : undefined);
    const selected = initial ? [] : extraPins();
    el("extraInputs").replaceChildren(node("small", "同次扫描"));
    for (let i = 0; i < 3; i++) {
        const menu = document.createElement("select");
        menu.id = "lane" + i;
        menu.setAttribute("aria-label", "附加通道 " + (i + 2));
        el("extraInputs").append(menu);
        select(menu.id, [["", "＋ 通道 " + (i + 2)], ...options], selected[i] || "");
        menu.onchange = planADC;
    }
    el("slowRef").value = val("adcRef");
    el("inputs").replaceChildren(
        ...options.map(([pin, label, locked]) => {
            const item = check(
                pin,
                label,
                !locked && (initial ? pin === "P003" : old.includes(pin)),
                resetADC,
            );
            item.firstChild.disabled = locked;
            return item;
        }),
    );
    planADC();
}
function durationADC(seconds) {
    if (seconds < 1) return (seconds * 1000).toFixed(2) + " ms";
    if (seconds < 60) return seconds.toFixed(2) + " s";
    return Math.floor(seconds / 60) + " 分 " + Math.floor(seconds % 60) + " 秒";
}
const extraPins = () =>
    Array.from(el("extraInputs").querySelectorAll("select"), (x) => x.value).filter(Boolean);
const analogPins = () => [val("adcPin"), ...extraPins()];
function planADC() {
    const pin = val("adcPin"),
        p = pinList.find((x) => x.Name === pin);
    const prefix = p?.Pin.split("-")[0];
    const ground = { J10: "J10-11 / 12", J9: "J9-5 / 11", U11: "U11-2" }[prefix];
    let where = "";
    if (p) {
        const n = Number(p.Pin.split("-")[1]);
        if (prefix === "J10")
            where = (n % 2 ? "下" : "上") + "排左起第 " + Math.ceil(n / 2) + " 脚";
        if (prefix === "J9") where = "PMOD1 上排左起第 " + (n - 6) + " 脚";
        if (prefix === "U11") where = "从右数第 " + n + " 脚";
    }
    el("adcLocate").hidden = !p;
    if (p) el("adcLocate").href = "/bench.html?resource=ADC&pin=" + p.Pin + "#pins";
    put(
        "adcWiring",
        p
            ? "元件面朝上，USB 在左。信号接 " +
                  p.Pin +
                  "（" +
                  where +
                  "），共地接 " +
                  ground +
                  "。" +
                  (p.Mode === "dac"
                      ? "当前同脚回读 DAC，请勿接外部输出。"
                      : "输入范围 0 到 AVCC，参考值仅用于换算。")
            : "板载电位器无需外接信号。",
    );
    if (!adcLog) return;
    const rate = num("adcRate"),
        n = num("adcCount"),
        ref = num("adcRef");
    const pins = analogPins(),
        lanes = pins.length,
        perBlock = lanes === 1 ? 236 : Math.floor(234 / lanes),
        maxPoints = Math.floor(2048 / lanes);
    const space = (adcLog.Capacity - adcLog.Blocks) * perBlock;
    for (const id of ["adcPin", "lane0", "lane1", "lane2"]) {
        const menu = el(id);
        if (!menu) continue;
        for (const opt of menu.options) {
            if (!opt.value) continue;
            const pin = pinList.find((x) => x.Name === opt.value);
            opt.disabled =
                (pin && !["input", "dac"].includes(pin.Mode)) ||
                (pins.includes(opt.value) && menu.value !== opt.value);
        }
        menu.disabled = adcActive;
    }
    const total = n || space,
        fast = rate * lanes > 5000,
        bytes = Math.ceil(total / perBlock) * 512;
    const valid =
        [rate, n, ref].every(Number.isInteger) &&
        n >= 0 &&
        n !== 1 &&
        rate >= 1 &&
        rate * lanes <= 100000 &&
        ref >= 1800 &&
        ref <= 5500;
    const locked =
        new Set(pins).size !== lanes ||
        pins.some((name) => {
            const pin = pinList.find((p) => p.Name === name);
            return pin && !["input", "dac"].includes(pin.Mode);
        });
    const fits = n >= 2 && n <= maxPoints;
    const canGrab = captureBudget(adcMemory, n, lanes, rate).fits;
    const canSave = captureBudget(adcMemory, fast ? n : 4 * perBlock, lanes, rate, false, true).fits;
    for (const id of ["drive", "release", "wavePlay"]) el(id).disabled = adcActive || playing;
    el("waveEnd").disabled = adcActive || !playing;
    el("adcGrab").disabled = adcActive || !valid || !fits || rate < 100 || locked || !canGrab;
    el("adcWrite").disabled =
        adcActive ||
        !valid ||
        locked ||
        !canSave ||
        !!adcLog.Sources ||
        !!adcLog.Fault ||
        !space ||
        total > space ||
        (fast && !fits);
    el("adcHalt").disabled = !adcActive;
    for (const id of ["sample", "once", "adcCount", "adcRate", "adcPin", "adcRef"])
        el(id).disabled = adcActive;
    put("adcTime", valid ? durationADC(total / rate) : "—");
    put("adcCost", valid ? (bytes / 1024).toLocaleString() + " KiB · " + bytes / 512 + " 块" : "—");
    put(
        "adcSpeed",
        !valid
            ? "—"
            : fast
              ? "采完再写"
              : total
                ? ((bytes * rate) / total / 1024).toFixed(2) + " KiB/s"
                : "—",
    );
    put("adcLeft", valid ? durationADC((fast ? Math.min(maxPoints, space) : space) / rate) : "—");
    let hint =
        "每次定时触发按 ADC 通道号顺序转换。每路最多 " +
        maxPoints +
        " 点，连续写入每路最多 " +
        Math.floor(5000 / lanes) +
        " Hz。超过后先抓再写。";
    if (!valid)
        hint =
            "每路 1 到 " +
            Math.floor(100000 / lanes) +
            " Hz，点数填 0 或至少 2，参考电压 1800 到 5500 mV。";
    else if (fast && !fits)
        hint = "快速采集每路需要 2 到 " + maxPoints + " 点。连续写入请降低采样率。";
    else if (adcActive) hint = "记录正在板端运行，可关闭网页。点停止会提交尾块。";
    else if (locked) hint = "该引脚已占用，请先释放。";
    else if (adcLog.Sources) hint = "总线记录正在运行，写 ADC 前请先停止总线记录。";
    else if (adcLog.Fault) hint = "Flash 校验出错，请先导出并清空。";
    else if (total > space || !space) hint = "剩余空间不足，请减少点数或导出后清空。";
    else if ((fits && !canGrab) || (!canSave && (!fast || fits)))
        hint += " 内存不足，可减少抓取点数或调低 CAN 队列深度，随后点击刷新。";
    put(
        "adcLimits",
        hint +
            " 每块 " +
            perBlock +
            " 组，剩余 " +
            space.toLocaleString() +
            " 组。抓取波形每路至少 100 Hz。",
    );
}
async function pollADC(initial = false) {
    const s = await lab("adcStatus");
    adcLog = await api("log/status");
    const ended = adcActive && !s.Running;
    adcActive = s.Running;
    if (initial || ended) {
        adcMemory = await api("memory");
        if (ended) {
            pinList = (await api("gpio/list")).filter(
                (p) => p.Mode !== "fixed" && p.Name !== "P200",
            );
            setupAnalog(false);
        }
    }
    if (adcActive) {
        sampling(false);
        el("adcPin").value = s.Pin;
        for (let i = 0; i < 3; i++) el("lane" + i).value = s.Pins[i + 1] || "";
        el("adcRate").value = s.Hz;
        if (initial) {
            el("adcCount").value = s.Target;
            el("adcRef").value = s.ReferenceMV;
            volts();
        }
    }
    if (initial || ended) el("adcBlock").value = Math.max(0, adcLog.Blocks - 1);
    put(
        "adcRunning",
        s.Target && (s.Running || adcLog.Blocks)
            ? s.Pins.map(adcLabel).join(" / ") +
                  " · " +
                  (s.Running ? "记录中" : "上次记录") +
                  " · 已存 " +
                  s.Saved +
                  " / " +
                  s.Target +
                  " 点" +
                  (s.Error ? " · 已中断，错误 " + s.Error : "")
            : "",
    );
    el("adcRunning").className = s.Error ? "error" : "good";
    for (const id of ["adcLoad", "adcExport"]) el(id).disabled = adcActive || !adcLog.Blocks;
    planADC();
}
function drawAnalog() {
    if (!adcData) return;
    const view = chart("adcPlot");
    if (!view) return;
    const { g, w, h } = view;
    for (let i = 0; i <= 4; i++)
        g.fillText(((adcData[0].ReferenceMV * (4 - i)) / 4000).toFixed(2), 7, (h * i) / 4);
    adcData.forEach((a, j) => {
        g.strokeStyle = palette[j];
        g.lineWidth = 1.5;
        g.beginPath();
        a.Codes.forEach((v, i) => {
            const x = 47 + (w * i) / Math.max(1, a.Codes.length - 1),
                y = h * (1 - v / 4095);
            if (i) g.lineTo(x, y);
            else g.moveTo(x, y);
        });
        g.stroke();
    });
}
const adcSeries = (v) => v.Channels ?? [v.ADC ?? v];
function showAnalog(v) {
    adcData = adcSeries(v);
    const a = adcData[0];
    el("adcView").hidden = false;
    el("adcInfo").replaceChildren(
        ...adcData.map((x, j) => {
            const item = node(
                "div",
                adcLabel(x.Pin) +
                    " · " +
                    x.Hz +
                    " Hz · " +
                    x.Codes.length +
                    " 点 · " +
                    x.MinMV +
                    " 到 " +
                    x.MaxMV +
                    " mV · 均值 " +
                    x.MeanMV +
                    " mV",
            );
            item.style.color = palette[j];
            return item;
        }),
    );
    put(
        "adcCursor",
        "起始点 " +
            a.Offset +
            " · 时长 " +
            durationADC(a.Codes.length / a.Hz) +
            " · 移动指针读取电压",
    );
    drawAnalog();
}
const adcHeader = (rows) => [
    "Index",
    "Seconds",
    ...rows.flatMap((x) => [x.Pin + "_Code", x.Pin + "_mV"]),
];
function analogRows(rows) {
    const a = rows[0];
    return a.Codes.map((v, i) => [
        a.Offset + i,
        ((a.Offset + i) / a.Hz).toFixed(8),
        ...rows.flatMap((x) => [x.Codes[i], ((x.Codes[i] * x.ReferenceMV) / 4096).toFixed(3)]),
    ]);
}
async function readAnalog(i) {
    const rows = await api("log/read", { Block: i });
    if (!rows[0]?.ADC && !rows[0]?.Channels) throw Error("该块不是 ADC 数据，请选择其他块号");
    return rows[0];
}
// 从选中块的会话起点导出, 分块生成文本, 不把整份记录展开成百万个 DOM 节点.
async function exportADC() {
    const first = await readAnalog(num("adcBlock"));
    const parts = [adcHeader(adcSeries(first)).join(",") + "\n"];
    const button = el("adcExport");
    let offset = 0;
    adcStopExport = false;
    el("adcCancel").hidden = false;
    try {
        for (let i = first.Session - 1; i < adcLog.Blocks; i++) {
            const rows = await api("log/read", { Block: i });
            if (adcStopExport) return;
            if (rows[0]?.Session !== first.Session) break;
            const series = adcSeries(rows[0]),
                a = series[0];
            if (!a || a.Offset !== offset) throw Error("记录序号不连续");
            parts.push(
                analogRows(series)
                    .map((v) => v.join(",") + "\n")
                    .join(""),
            );
            offset += a.Codes.length;
            button.textContent = "已读取 " + offset + " 点";
        }
        download(new Blob(parts, { type: "text/csv" }), "adc-session-" + first.Session + ".csv");
    } finally {
        button.textContent = "导出所选会话 CSV";
        el("adcCancel").hidden = true;
    }
}
function initAnalog() {
    for (const id of ["adcPin", "adcRate", "adcCount", "adcRef"])
        el(id).oninput = () => {
            planADC();
            if (id === "adcRef") {
                resetADC();
                volts();
                temperatures = [];
            }
        };
    bind("adcGrab", async () => {
        sampling(false);
        showAnalog(
            await lab("adcCapture", {
                Pins: analogPins(),
                Hz: num("adcRate"),
                Samples: num("adcCount"),
                ReferenceMV: num("adcRef"),
            }),
        );
    });
    bind("adcWrite", async () => {
        sampling(false);
        await lab("adcRecord", {
            Pins: analogPins(),
            Hz: num("adcRate"),
            Points: num("adcCount"),
            ReferenceMV: num("adcRef"),
        });
        adcActive = true;
        await pollADC();
    });
    bind("adcHalt", async () => {
        await lab("adcStop");
        await pollADC();
    });
    bind("adcLoad", async () => showAnalog(await readAnalog(num("adcBlock"))));
    bind("adcExport", exportADC);
    el("adcCancel").onclick = () => (adcStopExport = true);
    el("adcCSV").onclick = () => csv("adc-capture", [adcHeader(adcData), ...analogRows(adcData)]);
    el("adcPlot").onpointermove = (e) => {
        const a = adcData[0];
        const i = Math.max(
            0,
            Math.min(
                a.Codes.length - 1,
                Math.round(
                    ((e.offsetX - 47) / (el("adcPlot").clientWidth - 57)) * (a.Codes.length - 1),
                ),
            ),
        );
        put(
            "adcCursor",
            "#" +
                (a.Offset + i) +
                " · " +
                (((a.Offset + i) * 1e6) / a.Hz).toFixed(2) +
                " µs · " +
                adcData
                    .map(
                        (x) =>
                            x.Pin + " " + ((x.Codes[i] * x.ReferenceMV) / 4096).toFixed(2) + " mV",
                    )
                    .join(" · "),
        );
    };
}
