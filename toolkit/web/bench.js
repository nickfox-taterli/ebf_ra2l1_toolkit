"use strict";
const $ = (id) => document.getElementById(id);
const node = (tag, text, cls = "") => {
    const item = document.createElement(tag);
    item.textContent = text;
    item.className = cls;
    return item;
};
function notice(error) {
    $("notice").hidden = !error;
    $("notice").textContent = error?.message || "";
}
async function perform(fn) {
    notice();
    try {
        await fn();
    } catch (e) {
        notice(e);
    }
}
async function api(path, args = {}) {
    try {
        const v = await boardAPI(path, args);
        $("link").textContent = "已连接";
        $("link").className = "led good";
        return v;
    } catch (e) {
        $("link").textContent = "请求失败";
        $("link").className = "led error";
        throw e;
    }
}
function save(data, file) {
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob(data, { type: "application/octet-stream" }));
    a.download = file;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 5000);
}

// 坐标按尺寸图的元件面放置. 每个数组都是从左往右, 先画靠板顶的一排.
const range = (n, first = 1, step = 1) => Array.from({ length: n }, (_, i) => first + i * step);
const pmod = [...range(6, 7), ...range(6)];
const ports = {
    J10: {
        x: 80,
        y: 485,
        cols: 25,
        order: [...range(25, 2, 2), ...range(25, 1, 2)],
        title: "J10",
        hint: "上排偶数，下排奇数，1 脚在左下方",
    },
    J9: {
        x: 106,
        y: 11,
        cols: 6,
        order: pmod,
        title: "PMOD1 · J9",
        hint: "上排 7–12 靠板边，下排 1–6 靠板内",
    },
    J11: {
        x: 544,
        y: 11,
        cols: 6,
        order: pmod,
        title: "PMOD2 · J11",
        hint: "上排 7–12 靠板边，下排 1–6 靠板内",
    },
    U11: {
        x: 518,
        y: 399,
        cols: 6,
        order: range(6, 6, -1),
        title: "U11",
        hint: "1 脚在右端，P408 / P409 板载 2.2 kΩ 上拉",
    },
};
let current = "J10-13",
    pins = new Map(),
    refreshing = false,
    driving = false;
const buttons = new Map();
const dots = new Map();
let hoverPin;
const modes = pinModeLabels;
function svg(parent, tag, attrs) {
    const element = document.createElementNS("http://www.w3.org/2000/svg", tag);
    for (const [k, v] of Object.entries(attrs)) element.setAttribute(k, v);
    parent.append(element);
    return element;
}
function initHeaders() {
    for (const [key, port] of Object.entries(ports)) {
        const { x, y, cols, order, title } = port;
        const w = cols * 23,
            h = (order.length / cols) * 24 + 4;
        const g = svg($("headers"), "g", {
            transform: "translate(" + x + " " + y + ")",
            tabindex: 0,
            role: "button",
            "aria-label": title,
        });
        const btn = node("button", title);
        $("ports").append(btn);
        port.diagram = g;
        port.tab = btn;
        svg(g, "rect", { width: w, height: h, rx: 6 });
        svg(g, "text", { x: w / 2, y: key === "J10" ? -16 : h + 32 }).textContent = title;
        order.forEach((n, i) => {
            const id = key + "-" + n;
            const cx = 11.5 + 23 * (i % cols);
            const cy = 14 + 24 * Math.floor(i / cols);
            const dot = svg(g, "circle", { cx, cy, r: 7 });
            svg(dot, "title", {});
            // 外框独立画, 选中和筛选时保留针脚本身的电平色.
            svg(g, "path", { d: "M" + (cx - 10) + " " + (cy - 10) + "h20v20h-20z" });
            dot.onpointerenter = () => {
                hoverPin = id;
                showMapPin();
            };
            dot.onpointerleave = () => {
                hoverPin = null;
                showMapPin();
            };
            dots.set(id, dot);
            dot.dataset.pin = id;
        });
        const open = () => selectPin(key + "-1");
        btn.onclick = open;
        g.onclick = (e) => selectPin(e.target.dataset.pin || key + "-1");
        g.onkeydown = (e) => {
            if (e.key === "Enter" || e.key === " ") {
                e.preventDefault();
                open();
            }
        };
    }
}
function selectPin(id) {
    current = id;
    const key = id.split("-")[0],
        port = ports[key];
    for (const p of Object.values(ports)) {
        p.diagram.classList.toggle("active", p === port);
        p.tab.classList.toggle("active", p === port);
    }
    if (!buttons.has(id)) {
        buttons.clear();
        $("grid").className = key === "J10" ? "j10" : "";
        $("grid").replaceChildren();
        for (const n of port.order) {
            const name = key + "-" + n;
            const button = node("button", "");
            button.dataset.pin = name;
            button.append(node("small", n), node("i", ""), node("b", "—"));
            button.onclick = () => selectPin(name);
            $("grid").append(button);
            buttons.set(name, button);
        }
        $("orientation").textContent = port.hint;
    }
    renderPins();
    const btn = buttons.get(id),
        scroller = $("grid").parentElement;
    const left = btn.getBoundingClientRect().left - scroller.getBoundingClientRect().left;
    if (left < 0 || left + btn.offsetWidth > scroller.clientWidth) {
        scroller.scrollLeft += left - scroller.clientWidth / 2 + btn.offsetWidth / 2;
    }
}
function describe(p) {
    if (p.Mode === "fixed") return p.Name === "MD" ? "启动模式" : "固定接线";
    return (p.Pulse ? "脉冲 · " : "") + modes[p.Mode] + " · " + (p.Level ? "高" : "低");
}
function pinSignal(p) {
    if (p.Mode === "fixed") {
        if (p.Name === "GND") return "ground";
        return p.Name === "MD" ? "fixed" : "supply";
    }
    if (p.Pulse) return "pulse";
    if (!p.Writable && p.Name !== "P200") return "occupied";
    return p.Level ? "high" : "low";
}
function showMapPin() {
    const p = pins.get(hoverPin || current);
    $("mapPin").textContent = p ? [p.Pin, p.Name, describe(p)].join(" · ") : "正在读取引脚…";
}
function renderPins() {
    for (const [id, dot] of dots) {
        dot.classList.toggle("chosen", id === current);
        const p = pins.get(id);
        if (!p) continue;
        dot.dataset.signal = pinSignal(p);
        const info = [id, p.Name, describe(p)].join(" · ");
        if (dot.firstChild.textContent !== info) dot.firstChild.textContent = info;
    }
    showMapPin();
    for (const [id, btn] of buttons) {
        const p = pins.get(id);
        if (!p) continue;
        btn.lastChild.textContent = p.Name;
        btn.children[1].dataset.signal = pinSignal(p);
        btn.className = p.Mode === "fixed" ? "fixed" : "";
        btn.classList.add(pinSignal(p));
        btn.classList.toggle("chosen", id === current);
        btn.setAttribute("aria-pressed", String(id === current));
        btn.title = [id, p.Name, describe(p), p.Functions].join("  ");
        btn.setAttribute("aria-label", btn.title);
    }
    highlightMatches();
    const p = pins.get(current);
    for (const button of document.querySelectorAll("[data-mode],[data-pulse]")) {
        button.disabled =
            driving ||
            !p?.Writable ||
            p.Pulse ||
            (button.dataset.pulse && Array.from(pins.values()).some((v) => v.Pulse));
        button.classList.toggle("active", !!p && p.Mode === button.dataset.mode);
    }
    if (!p) return;
    $("pin").textContent = current;
    $("name").textContent = p.Name;
    $("level").textContent = describe(p);
    $("level").className = p.Level ? "good" : "";
    $("usage").textContent = p.Writable
        ? "开漏释放需上拉。脉冲结束后恢复原模式，同一时间一路。"
        : p.Mode === "fixed"
          ? "固定接线，不能配置 GPIO。"
          : p.Name === "P200"
            ? "NMI 输入，只读。"
            : "请先停止使用该脚的外设，再配置 GPIO。";
    const signals = p.Functions.split(" ").filter(Boolean);
    $("functions").replaceChildren(
        node("small", signals.length ? "复用信号" : p.Mode === "fixed" ? "板载接线" : "通用 GPIO"),
        ...signals.map((s) => node("code", s)),
    );
}
// 输入多个词取交集, 逗号分开时取并集. 仪器页就能一次标出整组线.
// 这里只切换图纸焦点, 不会调用 GPIO 输出或修改复用.
const matched = new Set();
const finderQuery = new URLSearchParams(location.search);
function search(focus = true) {
    const query = $("search").value.trim().toUpperCase();
    const kind = $("resource").value;
    const bank = $("portFilter").value;
    const free = $("onlyFree").checked;
    const list = $("found");
    list.replaceChildren();
    matched.clear();
    const terms = query
        .split(/[,，]+/)
        .map((x) => x.trim())
        .filter(Boolean);
    const enabled = !!(terms.length || kind || bank || free);
    list.hidden = !enabled;
    const groups = {};
    let idle = 0;
    if (enabled)
        for (const p of pins.values()) {
            const roles = p.Resources || [];
            if (free && (!p.Writable || p.Mode !== "input")) continue;
            if (bank && !roles.includes(bank)) continue;
            if (kind && !roles.some((r) => r.startsWith(kind))) continue;
            const header = p.Pin.split("-")[0];
            const labels = [p.Pin, p.Name, ports[header].title, p.Functions, ...roles]
                .join(" ")
                .toUpperCase();
            const match = (word) =>
                /^((J9|J10|J11|U11)-\d+|P\d{3})$/.test(word)
                    ? word === p.Pin || word === p.Name
                    : labels.includes(word);
            if (terms.length && !terms.some((t) => t.split(/\s+/).every(match))) continue;
            const words = terms.flatMap((t) => t.split(/\s+/));
            const details = roles.filter((r) =>
                kind ? r.startsWith(kind) : words.some((w) => r.includes(w)),
            );
            if (!details.length)
                details.push(
                    ...p.Functions.split(" ").filter((f) => words.some((w) => f.includes(w))),
                );
            const label = details.slice(0, 2).join(" · ").replace("METER", "捕获");
            const occupied = p.Mode !== "input" && p.Mode !== "fixed";
            if (p.Mode === "input" && p.Writable) idle++;
            const btn = node(
                "button",
                [p.Pin, p.Name, label, occupied ? modes[p.Mode] : ""].filter(Boolean).join(" · "),
            );
            btn.classList.toggle("occupied", occupied);
            btn.dataset.match = p.Pin;
            btn.onclick = () => selectPin(p.Pin);
            list.append(btn);
            matched.add(p.Pin);
            groups[header] = (groups[header] || 0) + 1;
        }
    for (const [key, port] of Object.entries(ports)) {
        port.tab.textContent = port.title + (enabled ? " (" + (groups[key] || 0) + ")" : "");
    }
    $("matches").textContent = enabled
        ? matched.size
            ? matched.size + " 个位置 · 高阻输入 " + idle + " 个"
            : "没有匹配的位置"
        : "按功能查找接线，点击结果定位";
    $("finderInfo").textContent =
        {
            PWM: "同一 GPT 的 A、B 共用频率，同一侧的复用脚只能选一个。",
            METER: "输入捕获独占所选 GPT，请避开已在输出 PWM 的定时器。",
            TTL: "按 SCI 编号配对 TX、RX。SCI9 与 485 共用，SCI1 和 SCI2 保留。",
            I2C: "这里列出 I²C 从机的 SCL 和 SDA。软件主机可另选两只空闲 GPIO。",
            SPI: "这里列出 SPI 从机的四根线。软件主机可另选空闲 GPIO。",
            PORT: "同一 PORT 的引脚能并行采样。旁观已配置的输出时不用改线。",
            ADC: "AN 为 ADC 通道号，P014 也可回读本板 DAC。",
        }[kind] || "";
    const first = matched.values().next().value;
    if (focus && first && !matched.has(current)) selectPin(first);
    else renderPins();
}
function highlightMatches() {
    for (const [id, dot] of dots) {
        dot.classList.toggle("match", matched.has(id));
        const item = buttons.get(id);
        if (item) item.classList.toggle("match", matched.has(id));
    }
    for (const b of $("found").children) b.classList.toggle("active", b.dataset.match === current);
}
$("search").oninput = () => search();
for (const name of ["resource", "portFilter", "onlyFree"]) $(name).onchange = () => search();
$("resetFilter").onclick = () => {
    $("search").value = $("resource").value = $("portFilter").value = "";
    $("onlyFree").checked = false;
    search();
};
function initFinder() {
    const banks = [
        ...new Set(
            [...pins.values()].flatMap((p) => p.Resources).filter((v) => v.startsWith("PORT")),
        ),
    ].sort();
    for (const bank of banks) $("portFilter").add(new Option(bank, bank));
    const resource = finderQuery.get("resource");
    if (resource && [...$("resource").options].some((o) => o.value === resource))
        $("resource").value = resource;
    const requested = finderQuery.get("pins") || finderQuery.get("pin") || "";
    const name = requested.split(",")[0];
    const first = [...pins.values()].find((p) => p.Pin === name || p.Name === name);
    if (first) selectPin(first.Pin);
    $("search").value = finderQuery.get("pins") || (resource ? "" : requested);
    search();
}
let revision = 0;
async function refreshPins() {
    if (refreshing || driving) return;
    refreshing = true;
    const start = revision;
    try {
        const data = await api("gpio/list");
        if (start !== revision) return;
        const first = !pins.size;
        pins = new Map(data.map((p) => [p.Pin, p]));
        if (first) initFinder();
        else search(false);
    } finally {
        refreshing = false;
    }
}
for (const btn of document.querySelectorAll("[data-mode],[data-pulse]")) {
    btn.onclick = () =>
        perform(async () => {
            const pulse = btn.dataset.pulse;
            const args = { Pin: current, Mode: pulse || btn.dataset.mode };
            if (pulse) {
                args.MS = Number($("duration").value);
                if (!Number.isInteger(args.MS) || args.MS < 1 || args.MS > 65535)
                    throw Error("脉冲宽度应为 1 到 65535 ms 的整数");
            }
            driving = true;
            ++revision;
            renderPins();
            try {
                const p = await api(pulse ? "gpio/pulse" : "gpio/set", args);
                pins.set(p.Pin, p);
                if (pulse) setTimeout(() => perform(refreshPins), args.MS + 40);
            } finally {
                driving = false;
                renderPins();
            }
            await refreshPins();
        });
}

// 导出时冻结末块号, 不追着还在写入的记录跑.
const checks = Array.from(document.querySelectorAll("#sources input"));
let log,
    block = 0,
    exporting = false,
    stopExport = false,
    reading = false;
function updateLog(s) {
    log = s;
    const active = !!s.Sources;
    const full = s.Blocks === s.Capacity;
    $("logState").textContent = s.Fault
        ? "写入或校验失败，请导出后清空"
        : full
          ? "已写满"
          : active
            ? s.Sources === 16
                ? "ADC 记录中"
                : "记录中"
            : "已停止";
    $("logState").className = s.Fault ? "error" : active ? "good" : "";
    $("capacity").max = s.Capacity;
    $("capacity").value = s.Blocks;
    $("stats").replaceChildren();
    for (const [name, value] of [
        ["已写入块", s.Blocks + " / " + s.Capacity],
        ["记录数", s.Records],
        ["会话", s.Session],
        ["本次丢弃", s.Dropped],
        ["待写入", s.PendingBytes + " B"],
        ["占用内存", s.BufferBytes + " B"],
    ]) {
        const item = node("small", name);
        item.append(node("b", value, name === "本次丢弃" && value ? "error" : ""));
        $("stats").append(item);
    }
    checks.forEach((c, i) => {
        if (active) c.checked = !!(s.Sources & (1 << i));
        c.disabled = active;
    });
    $("startLog").disabled = active || full || !!s.Fault;
    $("stopLog").disabled = !active;
    $("eraseLog").disabled = active || exporting;
    $("download").disabled = !s.Blocks && !exporting;
    $("index").max = Math.max(s.Blocks - 1, 0);
    $("index").disabled = !s.Blocks;
    $("last").disabled = !s.Blocks;
    $("prev").disabled = block === 0;
    $("next").disabled = block + 1 >= s.Blocks;
}
async function showLog(index) {
    if (reading) return;
    reading = true;
    try {
        if (!Number.isInteger(index) || index < 0 || index >= Math.max(1, log.Blocks))
            throw Error("块号超出范围");
        $("noEvents").hidden = !!log.Blocks;
        const entries = log.Blocks ? await api("log/read", { Block: index }) : [];
        block = index;
        $("index").value = block;
        $("noEvents").hidden = !!entries.length;
        $("events").replaceChildren();
        for (const e of entries) {
            const row = node("tr", "");
            const can = e.Source === "can";
            for (const v of [
                e.Number,
                e.Session,
                e.MS,
                e.Source.toUpperCase(),
                e.Direction,
                can ? [e.ID, e.Format, e.Type, "DLC " + e.DLC].join(" ") : e.ID,
                e.Data,
            ]) {
                row.append(node("td", v, v === "TX" ? "tx" : v === "RX" ? "rx" : ""));
            }
            if (e.Logic) {
                const jump = node("a", "查看波形 ↗");
                jump.href =
                    "/studio.html?mode=logic&session=" + e.Session + "&start=" + e.Logic.Offset;
                jump.target = "_blank";
                row.lastChild.append(" ", jump);
            }
            $("events").append(row);
        }
        updateLog(log);
    } finally {
        reading = false;
    }
}
async function refreshLog(action = "status", args = {}) {
    const s = await api("log/" + action, args);
    updateLog(s);
    await showLog(Math.max(0, s.Blocks - 1));
}
$("startLog").onclick = () =>
    perform(() =>
        refreshLog("start", { Sources: checks.filter((c) => c.checked).map((c) => c.value) }),
    );
$("stopLog").onclick = () => perform(() => refreshLog("stop"));
$("eraseLog").onclick = () => {
    if (confirm("清空 W25Q32 上的所有调试记录？该操作无法撤销。"))
        perform(() => refreshLog("clear", { Confirm: true }));
};
$("index").onchange = () => perform(() => showLog(+$("index").value));
$("next").onclick = () => perform(() => showLog(block + 1));
$("prev").onclick = () => perform(() => showLog(block - 1));
$("last").onclick = () => perform(() => refreshLog());
$("download").onclick = () =>
    perform(async () => {
        if (exporting) {
            stopExport = true;
            return;
        }
        const parts = [];
        const { Blocks } = log;
        exporting = true;
        stopExport = false;
        updateLog(log);
        try {
            for (let i = 0; i < Blocks; i++) {
                $("download").textContent = "取消导出 " + (i + 1) + " / " + Blocks;
                const rows = await api("log/read", { Block: i });
                if (stopExport) return;
                parts.push(rows.map((v) => JSON.stringify(v) + "\n").join(""));
            }
            save(parts, "ra2l1-" + Date.now() + ".jsonl");
        } finally {
            $("download").textContent = "导出全部 JSONL";
            exporting = false;
            updateLog(log);
        }
    });

// 同一份示例也可以直接保存到文件运行. 浏览器只负责编辑和展示结果.
const samples = {
    status: {
        Steps: [
            { Op: "info" },
            { Op: "memory" },
            { Op: "can.status" },
            { Op: "rs485.status" },
            { Op: "ttl.list" },
            { Op: "log.status" },
        ],
    },
    gpio: {
        Steps: [
            { Op: "gpio.set", Args: { Pin: "J10-15", Mode: "input" } },
            { Op: "gpio.set", Args: { Pin: "J10-13", Mode: "high" } },
            { Op: "gpio.get", Args: { Pin: "P003" }, Expect: { Level: true } },
            { Op: "gpio.pulse", Args: { Pin: "P407", Mode: "low", MS: 400 } },
            { Op: "gpio.get", Args: { Pin: "P003" }, Expect: { Level: false } },
            { Op: "gpio.get", Args: { Pin: "P003" }, Expect: { Level: true }, TimeoutMS: 1200 },
        ],
        Finally: [{ Op: "gpio.set", DelayMS: 420, Args: { Pin: "P407", Mode: "input" } }],
    },
    ttl: {
        Steps: [
            { Op: "ttl.start", Args: { RXPin: "P100", Baud: 115200 } },
            { Op: "ttl.send", Args: { RXPin: "P100", Text: "OK" } },
            {
                Op: "ttl.read",
                Args: { RXPin: "P100" },
                Expect: { Direction: "RX", Hex: "4F 4B" },
                TimeoutMS: 1000,
            },
        ],
        Finally: [{ Op: "ttl.stop", Args: { RXPin: "P100" } }],
    },
    record: {
        Steps: [
            { Op: "log.start", Args: { Sources: ["can", "rs485"] } },
            { Op: "log.status", DelayMS: 5000 },
        ],
        Finally: [{ Op: "log.stop" }],
    },
};
const storeKey = "ra2l1.sequence.v1";
const editor = $("script");
const stepBlocks = blockEditor(editor, false);
editor.value =
    sessionStorage.getItem("lab-import") ??
    localStorage.getItem(storeKey) ??
    JSON.stringify(samples.status, null, 2);
sessionStorage.removeItem("lab-import");
editor.oninput = () => localStorage.setItem(storeKey, editor.value);
$("sample").onchange = (e) => {
    if (!e.target.value) return;
    editor.value = JSON.stringify(samples[e.target.value], null, 2);
    editor.oninput();
    stepBlocks.reload();
    e.target.value = "";
};
$("save").onclick = () => save([editor.value], "ra2l1.json");
$("upload").onclick = () => $("file").click();
$("file").onchange = (e) =>
    perform(async () => {
        const file = e.target.files[0];
        e.target.value = "";
        if (file) {
            editor.value = await file.text();
            editor.oninput();
            stepBlocks.reload();
        }
    });
$("execute").onclick = () =>
    perform(async () => {
        $("results").replaceChildren();
        $("result").textContent = "正在运行…";
        $("result").className = "";
        const controls = [$("execute"), $("upload"), $("sample"), editor];
        $("blocks").inert = true;
        controls.forEach((x) => (x.disabled = true));
        try {
            const report = await api("run", JSON.parse(editor.value));
            $("result").textContent =
                (report.OK ? "通过" : "失败") + " · " + report.Results.length + " 步";
            $("result").className = report.OK ? "good" : "error";
            report.Results.forEach((s, i) => {
                const d = node("details", "");
                d.open = !!s.Error;
                d.append(
                    node(
                        "summary",
                        [
                            i + 1,
                            s.Cleanup ? "收尾" : "",
                            s.Op,
                            s.ElapsedMS + " ms",
                            s.Error || "通过",
                        ].join(" "),
                        s.Error ? "error" : "good",
                    ),
                );
                d.append(node("pre", JSON.stringify(s.Value, null, 2)));
                $("results").append(d);
            });
        } catch (e) {
            $("result").textContent = "执行出错";
            $("result").className = "error";
            throw e;
        } finally {
            $("blocks").inert = false;
            controls.forEach((x) => (x.disabled = false));
        }
    });
const monitor = makeMonitor(api, notice);
let page;
function refresh() {
    if (page === "live") return monitor(true);
    if (page === "pins") return refreshPins();
    if (page === "log") return refreshLog();
    return stepBlocks.connect();
}
function openPage() {
    page = location.hash.slice(1);
    if (page !== "live") monitor(false);
    if (!["pins", "log", "run", "live"].includes(page)) page = "pins";
    document.title =
        "RA2L1 Toolkit · " + { live: "多路监视", pins: "引脚", log: "Flash", run: "自动化" }[page];
    for (const el of document.querySelectorAll("[data-page]")) el.hidden = el.dataset.page !== page;
    if (page === "pins") selectPin(current);
    perform(refresh);
}
initHeaders();
openPage();
window.addEventListener("hashchange", openPage);
$("sync").onclick = () => perform(refresh);
setInterval(() => {
    if (document.hidden) return;
    if (page === "pins" && ($("watch").checked || Array.from(pins.values()).some((p) => p.Pulse)))
        perform(refreshPins);
    if (page === "log" && log?.Sources && !exporting && !reading)
        perform(async () => {
            const s = await api("log/status");
            if (!log.Sources) return;
            const follow = block === Math.max(log.Blocks - 1, 0) && s.Blocks !== log.Blocks;
            updateLog(s);
            if (follow) await showLog(Math.max(0, s.Blocks - 1));
        });
}, 1000);
