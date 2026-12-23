"use strict";
const $ = (id) => document.getElementById(id);
const ttl = new URLSearchParams(location.search).get("port") === "ttl";
const port = ttl ? "ttl" : "rs485";
const label = ttl ? "TTL" : "RS-485";
let lastPorts = Date.now(),
    routes = [],
    ports = [],
    pins = [];
let selectedRoute = 0;
const routeArgs = (r) => ({ TXPin: r.TXPin, RXPin: r.RXPin });
function title(r) {
    return "SCI" + r.SCI + " · " + r.TX + " / " + r.RX;
}
function wiring() {
    if (!ttl) {
        $("wiring").textContent =
            "板载 485 使用 SCI9，与 J9-2 / J9-3 的 TTL 共用通道。SCI0 和 SCI3 可同时运行。";
        return;
    }
    const r = routes[selectedRoute];
    if (!r) return;
    const lines = $("lines").value;
    const tx = lines === "rx" ? "" : r.TX + " " + r.TXPin + " TX → 对端 RX，";
    const rx = lines === "tx" ? "" : r.RX + " " + r.RXPin + " RX ← 对端 TX，";
    const pad = r.TX === "R52" && tx ? "R52 仅限电阻未焊时的 MCU 侧焊盘。" : "";
    $("wiring").textContent =
        tx +
        rx +
        r.GND +
        " GND。3.3 V 逻辑。" +
        pad +
        "切换查看不会停止其他通道。短接时请勿打开自动回显。";
    const link = document.createElement("a");
    const list = [tx && r.TX !== "R52" && r.TX, rx && r.RX, r.GND].filter(Boolean);
    link.href = "/bench.html?pins=" + list.join(",") + "#pins";
    link.target = "_blank";
    link.textContent = " 定位排针 ↗";
    $("wiring").append(link);
}

// 只占用实际使用的脚. 同一 SCI 的其它复用位置也不能开第二个串口.
function conflict(index) {
    const r = routes[index];
    const active = ports.find((p) => p.SCI === (ttl ? r.SCI : 9));
    if (!active) return "等待同步";
    if (active.Running) {
        if (active.Kind === port && (!ttl || active.Route === index)) return "";
        return (
            "SCI" +
            active.SCI +
            " 已由 " +
            (active.Kind === "ttl" ? title(routes[active.Route]) : "RS-485") +
            " 使用，请先停止该通道。"
        );
    }
    if (!ttl) return "";
    const lines = $("lines").value;
    for (const name of [lines === "rx" ? "" : r.TXPin, lines === "tx" ? "" : r.RXPin]) {
        const pin = pins.find((p) => p.Name === name);
        if (pin && pin.Mode !== "input")
            return name + " 当前为 " + pin.Mode + "，请先在引脚页恢复输入。";
    }
    return "";
}
function updateChoices() {
    if (!ports.length) return;
    if (ttl) {
        for (const [i, r] of routes.entries()) {
            const o = $("route").options[i];
            const reason = conflict(i);
            o.disabled = !!reason;
            o.title = reason;
            o.textContent =
                title(r) +
                (reason ? " · 占用" : ports.some((p) => p.Route === i) ? " · 运行中" : "");
        }
    }
    const reason = conflict(selectedRoute);
    $("conflict").textContent = reason;
    $("conflict").hidden = !reason;
    wiring();
}
async function resources() {
    ports = await boardAPI("ttl/list", {});
    if (ttl) pins = await boardAPI("gpio/list", {});
    $("ports").replaceChildren(
        ...ports.map((p) => {
            const item = document.createElement("button");
            item.type = "button";
            item.className = p.Running ? "inUse" : "";
            item.textContent =
                "SCI" +
                p.SCI +
                " · " +
                (p.Running
                    ? (p.Kind === "ttl"
                          ? p.Lines === "rx"
                              ? "只收 " + p.RXPin
                              : p.Lines === "tx"
                                ? "只发 " + p.TXPin
                                : p.TXPin + " / " + p.RXPin
                          : "RS-485") +
                      " · " +
                      p.Baud
                    : "空闲");
            item.disabled = !p.Running;
            item.onclick = () => {
                if (busy) return;
                if (ttl && p.Kind === "ttl") switchRoute(p.Route);
                else if (p.Kind !== port)
                    location.href =
                        p.Kind === "ttl" ? "/rs485.html?port=ttl#r" + p.Route : "/rs485.html";
            };
            return item;
        }),
    );
    updateChoices();
    // 其它标签页或脚本也能启停端口. 停掉当前通道时立刻让出选择器.
    if (!busy && connected) {
        const current = ports.find((p) => p.Kind === port && (!ttl || p.Route === selectedRoute));
        if (!current && state.Running) {
            watching = false;
            status({ ...state, Running: false, Repeating: false });
        } else if (current) {
            status(current, !state.Running);
        }
    }
}
function switchRoute(i) {
    if (busy) return;
    watching = false;
    act(async () => {
        selectedRoute = i;
        $("route").value = i;
        // 离开已运行的通道时解除旧模式, 不能把回显或从站模式带到新接线上.
        if (state.Running) $("lines").value = "both";
        $("mode").value = "raw";
        await sync(false);
    });
}
if (ttl) {
    $("start").textContent = "启动 TTL";
    $("off").textContent = "停止 TTL";
    $("routeLabel").hidden = $("linesLabel").hidden = false;
    $("route").onchange = () => switchRoute(+$("route").value);
    $("lines").onchange = () => {
        updateChoices();
        check();
    };
}
let board = false,
    watching = false,
    paused = false,
    busy = false,
    connected = false,
    tab = "hex",
    state = {},
    serial = 0,
    historyRows = [],
    pending = null;
let rx = 0,
    tx = 0,
    lastCheck = 0,
    dirty = false,
    paint = 0;
const str = (bytes) =>
    Array.from(bytes, (b) => b.toString(16).toUpperCase().padStart(2, "0")).join(" ");
const bytes = (s) => Uint8Array.from(s.split(" "), (n) => parseInt(n, 16));
const text = new TextDecoder();
const encoder = new TextEncoder();
const num = (id, min = 0, max = 0xffffffff) => {
    const v = $(id).value;
    if (v === "" || !Number.isInteger(+v) || +v < min || +v > max) {
        throw Error("数值范围为 " + min + " 到 " + max);
    }
    return +v;
};

function msg(s, error = false) {
    $("message").textContent = s;
    $("message").classList.toggle("error", error);
}

function api(a, o = {}) {
    if (ttl && routes.length && a !== "about") o = { ...o, ...routeArgs(routes[selectedRoute]) };
    return boardAPI(port + "/" + a, o);
}

function check() {
    const blocked = busy || !connected;
    for (const id of ["start", "off", "watch", "send", "every", "cancel"]) {
        $(id).disabled = blocked;
    }
    $("sync").disabled = busy;
    $("route").disabled = blocked;
    $("lines").disabled = blocked || !!state.Running;
    $("start").disabled ||= !ports.length || !!conflict(selectedRoute);
    $("off").disabled ||= !state.Running;
    const single = ttl && $("lines").value !== "both";
    if (single) $("mode").value = "raw";
    $("mode").disabled = single;
    $("pause").disabled = !watching;
    $("watch").textContent = watching ? "停止读取" : "开始读取";
    $("pause").textContent = paused ? "继续刷新" : "暂停刷新";
    $("link").classList.toggle("online", connected);
    $("link").textContent = connected ? (watching ? "读取中" : "已连接") : "未连接";
    $("send").disabled ||= board && (!state.Running || state.Repeating || state.Lines === "rx");
    for (const button of document.querySelectorAll(".sendFrame")) {
        button.disabled = $("send").disabled;
    }
    $("every").disabled ||=
        !state.Running || state.Repeating || state.Echo || !!state.Slave || state.Lines === "rx";
    $("cancel").disabled ||= !state.Repeating;
    $("addrLabel").hidden = $("mode").value !== "slave";
    $("bits").disabled = board && $("mode").value === "slave";
    if ($("bits").disabled) {
        $("bits").value = "8";
    }
}

function counts() {
    $("rx").textContent = "RX " + (board ? state.RX || 0 : rx) + " B";
    $("tx").textContent = "TX " + (board ? state.TX || 0 : tx) + " B";
}

function status(s, write = false) {
    state = s;
    const format = s.Baud + " · " + s.Bits + s.Parity + s.Stop;
    if (board) {
        $("actual").textContent = s.Running
            ? format + " · " + (s.Echo ? "回显" : s.Slave ? "从站 " + s.Slave : "普通收发")
            : "已停止";
        $("diag").textContent =
            "串口错误 " +
            s.Errors +
            "　溢出 " +
            s.Overrun +
            "　记录丢失 " +
            s.Lost +
            "　CRC 错误 " +
            s.BadCRC +
            "　错过 " +
            s.Skipped;
        $("diag").classList.toggle(
            "error",
            !!(s.Errors || s.Overrun || s.Lost || s.BadCRC || s.Skipped),
        );
        $("activity").textContent = s.Repeating
            ? "每 " + s.Period + " ms · " + (s.Remaining ? "剩余 " + s.Remaining + " 次" : "持续")
            : s.Running
              ? "实际 " + s.Actual + " baud · " + s.Gap + " ms 分包"
              : "";
    } else {
        $("actual").textContent = format;
        $("diag").textContent = "按本页累计";
    }
    if (ttl && s.Running) $("lines").value = s.Lines;
    updateChoices();
    if (write && s.Baud) {
        for (const k of ["Baud", "Bits", "Parity", "Stop"]) {
            $(k.toLowerCase()).value = s[k];
        }
        $("mode").value = s.Echo ? "echo" : s.Slave ? "slave" : "raw";
        $("slave").value = s.Slave || 1;
        $("gap").value = s.Gap || 0;
    }
    counts();
    check();
}

async function act(fn) {
    if (busy) {
        return;
    }
    busy = true;
    check();
    try {
        if (pending) {
            await pending.catch(() => {});
        }
        await fn();
    } catch (e) {
        msg(e.message, true);
    } finally {
        busy = false;
        check();
    }
}

function append(v) {
    for (const r of v.Rows || []) {
        r.i = ++serial;
        r.text = text.decode(bytes(r.Hex));
        if (r.Direction === "RX") {
            rx += r.Length;
        } else {
            tx += r.Length;
        }
        historyRows.push(r);
        dirty = true;
    }
    if (historyRows.length > 20000) {
        historyRows.splice(0, historyRows.length - 20000);
    }
    if (!paused) {
        counts();
    }
}

function selected() {
    const dir = $("dir").value,
        q = $("find").value.trim().toUpperCase();
    return historyRows.filter(
        (r) =>
            (!dir || dir === r.Direction) &&
            (!q ||
                r.Hex.replaceAll(" ", "").includes(q.replaceAll(" ", "")) ||
                r.text.toUpperCase().includes(q)),
    );
}

function render() {
    const all = selected(),
        show = all.slice(-500),
        ascii = $("asText").checked;
    $("view").textContent = ascii ? "数据 (UTF-8)" : "数据 (HEX)";
    $("crcHead").hidden = !$("showCRC").checked;
    $("rows").replaceChildren(
        ...show.map((r) => {
            const row = document.createElement("tr");
            for (const v of [r.i, r.Direction, r.Time, r.Length, ascii ? r.text : r.Hex]) {
                row.insertCell().textContent = v;
            }
            row.cells[1].className = r.Direction.toLowerCase();
            if ($("showCRC").checked) {
                const cell = row.insertCell();
                cell.textContent = r.CRC;
                if (r.CRC === "通过") {
                    cell.className = "pass";
                }
            }
            const load = document.createElement("button");
            load.textContent = "载入";
            load.onclick = () => loadBytes(r.Hex);
            row.insertCell().append(load);
            return row;
        }),
    );
    $("shown").textContent =
        "显示 " + show.length + " / " + all.length + "　缓存 " + historyRows.length;
    $("empty").hidden = !!show.length;
    $("hint").textContent = historyRows.length
        ? "没有匹配记录"
        : watching
          ? "等待串口数据"
          : "启动 " + label + " 或读取现有记录";
    if ($("follow").checked) {
        $("scroll").scrollTop = $("scroll").scrollHeight;
    }
    paint = Date.now();
    dirty = false;
}

function clear() {
    historyRows = [];
    serial = 0;
    rx = 0;
    tx = 0;
    counts();
    render();
}

// 上一次请求结束才安排下一轮. 暂停刷新时仍然取数据, 免得设备的队列装满.
async function tick() {
    let delay = 45;
    if (!busy && connected && watching) {
        pending = (async () => {
            const v = await api("read");
            append(v);
            if (v.Rows?.length) {
                delay = 1;
            }

            if (board && watching && Date.now() - lastCheck > 600) {
                status(await api("status"));
                lastCheck = Date.now();
            }
        })();
        try {
            await pending;
        } catch (e) {
            watching = false;
            connected = false;
            check();
            msg(e.message, true);
        } finally {
            pending = null;
        }
    }
    if (dirty && !paused && Date.now() - paint > 90) {
        render();
    }
    if (!busy && connected && !document.hidden && Date.now() - lastPorts > 3000) {
        lastPorts = Date.now();
        pending = resources();
        try {
            await pending;
            check();
        } catch (e) {
            msg(e.message, true);
        } finally {
            pending = null;
        }
    }
    setTimeout(tick, delay);
}

async function sync(scan) {
    watching = false;
    paused = false;
    connected = false;
    if (scan) {
        const v = await api("about");
        board = v.board;
        if (ttl) {
            routes = v.routes;
            const hash = /^#r([0-9]+)$/.exec(location.hash);
            if (hash && routes[+hash[1]]) {
                selectedRoute = +hash[1];
                history.replaceState(null, "", location.pathname + location.search);
            }
            $("route").replaceChildren(...routes.map((r, i) => new Option(title(r), i)));
            $("route").value = selectedRoute;
            wiring();
        }
        document.body.classList.toggle("tool", !board);
        $("brand").textContent = board ? "RA2L1 Toolkit" : "H7-TOOL";
        document.title = $("brand").textContent + " · " + label;

        $("baud").replaceChildren(...v.rates.map((x) => new Option(x, x, false, x === 115200)));
        if (!board) {
            $("off").textContent = "退出组合模式";
            $("off").title = "同时退出 CAN 和串口助手";
        }
    }
    await resources();
    const s = await api("status");
    connected = true;
    clear();
    status(s, true);
    // 两种接口共用接收队列, 同步状态时不拿走别的窗口在等的数据.
    watching = false;
    msg(
        board
            ? "点击开始读取查看收发记录。空闲分包填 0 自动计算。"
            : "串口与 CAN 共用 H7 工作模式。需要两者同时工作时请勾选“同时启用 CAN”。",
    );
    render();
}

function crc(data) {
    let v = 65535;
    for (const b of data) {
        v ^= b;
        for (let i = 0; i < 8; i++) {
            v = v & 1 ? (v >> 1) ^ 0xa001 : v >> 1;
        }
    }
    return [v & 255, v >> 8];
}

function word(s) {
    if (!/^[a-f\d]{1,4}$/i.test(s)) {
        throw Error("请填写 1 到 4 位十六进制寄存器值");
    }
    const n = parseInt(s, 16);
    return [n >> 8, n & 255];
}

// RTU 寄存器用高字节在前, 末尾 CRC 反过来. 预览和发送共用这份数据.
function payload() {
    let data,
        withCRC = tab === "rtu" || $("crc").checked;
    if (tab === "hex") {
        const s = $("data").value.replace(/\s/g, "");
        if (!/^(?:[a-f\d]{2})+$/i.test(s)) {
            throw Error("请输入完整的 HEX 字节");
        }
        data = s.match(/../g).map((b) => parseInt(b, 16));
    } else if (tab === "text") {
        data = Array.from(encoder.encode($("data").value + ($("newline").checked ? "\r\n" : "")));
    } else {
        const fn = +$("function").value;
        data = [num("unit", 1, 247), fn, ...word($("register").value.trim())];
        if (fn === 3) {
            data.push(0, num("qty", 1, 125));
        } else {
            const list = $("values").value.trim().split(/\s+/);
            if ((fn === 6 && list.length !== 1) || list.length > 123) {
                throw Error("请检查写入寄存器数量");
            }
            if (fn === 16) {
                data.push(0, list.length, 2 * list.length);
            }
            for (const v of list) {
                data.push(...word(v));
            }
        }
    }
    if (!data.length || data.length + (withCRC ? 2 : 0) > 256) {
        throw Error("线上数据应为 1 到 256 字节");
    }
    const raw = withCRC ? [...data, ...crc(data)] : data;
    if (state.Bits === 7 && raw.some((v) => v > 127)) {
        throw Error("当前为 7 位数据，无法完整发送这些字节");
    }
    return { raw, request: { Data: str(data), CRC: withCRC } };
}

function preview() {
    $("qtyLabel").hidden = $("function").value !== "3";
    $("valuesLabel").hidden = !$("qtyLabel").hidden;
    if (tab !== "rtu" && !$("data").value) {
        $("bytes").textContent = "线上数据 · 0 B";
        $("preview").textContent = "输入后预览实际发送的字节";
        $("preview").className = "";
        return;
    }
    try {
        const { raw } = payload();
        $("bytes").textContent = "线上数据 · " + raw.length + " B";
        $("preview").textContent = str(raw);
        $("preview").className = "";
    } catch (e) {
        $("bytes").textContent = "线上数据";
        $("preview").textContent = e.message;
        $("preview").className = "error";
    }
}
const drafts = { hex: "", text: "" };
const addCRC = { hex: false, text: false };

function selectTab(t) {
    if (tab !== "rtu") {
        drafts[tab] = $("data").value;
        addCRC[tab] = $("crc").checked;
    }
    tab = t;
    $("raw").hidden = t === "rtu";
    $("rtu").hidden = t !== "rtu";
    $("newlineLabel").hidden = t !== "text";
    if (t !== "rtu") {
        $("data").value = drafts[t];
    }
    $("crc").checked = !!addCRC[t];
    $("data").placeholder = t === "text" ? "输入要发送的文本" : "输入要发送的 HEX 字节";
    for (const el of document.querySelectorAll("[data-tab]")) {
        el.classList.toggle("on", el.dataset.tab === t);
    }
    preview();
}
for (const el of document.querySelectorAll("[data-tab]")) {
    el.onclick = () => selectTab(el.dataset.tab);
}
for (const el of document.querySelectorAll("aside input,aside select,textarea")) {
    el.oninput = preview;
}
$("mode").onchange = check;

$("start").onclick = () =>
    act(async () => {
        const slave = board && $("mode").value === "slave" ? num("slave", 1, 247) : 0;
        const v = await api("start", {
            Lines: ttl ? $("lines").value : undefined,
            Baud: num("baud"),
            Bits: num("bits"),
            Stop: num("stop"),
            Parity: $("parity").value,
            Gap: num("gap"),
            Echo: board && $("mode").value === "echo",
            Slave: slave,
            WithCAN: !board && $("withCAN").checked,
        });
        await resources();
        status(v);
        watching = true;
        paused = false;
        clear();
        preview();
        msg("配置已写入，正在读取收发记录。");
    });

$("off").onclick = () =>
    act(async () => {
        const s = await api("stop");
        await resources();
        watching = false;
        paused = false;
        if (board) {
            status(s);
        }
        msg(board ? label + " 已停止。" : "已退出 H7 组合模式。重新使用 CAN 时请启动 CAN。");
    });

// 快捷帧已经包含最终字节, 不套用编辑器当前勾选的附加项.
async function sendOnce(request) {
    const v = await api("send", request);
    append(v);
    if (board) {
        status(v);
    }
    if (!paused) {
        render();
    }
    msg("已提交发送，请核对对端 RX 记录。");
}

$("send").onclick = () => act(() => sendOnce(payload().request));

$("every").onclick = () =>
    act(async () => {
        status(
            await api("every", {
                ...payload().request,
                Period: num("period", 1, 86400000),
                Count: num("count"),
            }),
        );
        msg("周期任务已提交，关闭网页后仍在板端执行。");
    });

$("cancel").onclick = () =>
    act(async () => {
        status(await api("cancel"));
        msg("已取消后续发送。");
    });

$("sync").onclick = () => act(() => sync(true));

$("watch").onclick = () => {
    watching = !watching;
    paused = false;
    check();
    render();
};

$("pause").onclick = () => {
    paused = !paused;
    check();
    if (!paused) {
        render();
    }
};

$("clear").onclick = clear;
$("showCRC").onchange = render;
$("find").oninput = render;
$("dir").onchange = render;
$("asText").onchange = render;
$("follow").onchange = render;

$("export").onclick = () => {
    const withCRC = $("showCRC").checked;
    const headers = "序号,时间秒,方向,字节数,数据" + (withCRC ? ",RTU CRC" : "");
    const csv = selected().map((r) => {
        const fields = [r.i, r.Time, r.Direction, r.Length, r.Hex];
        if (withCRC) {
            fields.push(r.CRC);
        }
        return fields.join(",");
    });
    const el = document.createElement("a");
    el.href = URL.createObjectURL(
        new Blob(["\uFEFF" + headers + "\r\n", csv.join("\r\n")], {
            type: "text/csv",
        }),
    );
    el.download = port.toUpperCase() + "-" + Date.now() + ".csv";
    el.click();
    setTimeout(() => URL.revokeObjectURL(el.href), 1500);
};

// 从监视器载入的是线上字节, 可能已经含有 CRC. 先关闭附加项再填 HEX.
function loadBytes(hex) {
    editFrame(null);
    selectTab("hex");
    $("data").value = hex;
    $("crc").checked = false;
    preview();
    $("data").focus();
    msg("已载入原始字节，可编辑后发送或保存。");
}

// 保存输入和附加项, 不是只留最终的 HEX. 再次载入字符串时还能直接改文字.
function serialPreset(entry) {
    if (entry.id !== undefined) {
        throw Error("请选择串口帧库");
    }
    const type = entry.type ?? "hex";
    if (!["text", "hex"].includes(type)) {
        throw Error("请选择 HEX 或字符串");
    }

    const data = entry.data ?? entry.hex;
    if (typeof data !== "string") {
        throw Error("缺少帧内容");
    }

    const newline = type === "text" && entry.newline === true;
    const appendCRC = entry.crc === true;
    let raw;
    if (type === "text") {
        raw = Array.from(encoder.encode(data + (newline ? "\r\n" : "")));
    } else {
        const hex = data.replace(/\s/g, "");
        if (!/^(?:[a-f0-9]{2}){1,256}$/i.test(hex)) {
            throw Error("请填写 1 到 256 个 HEX 字节");
        }
        raw = hex.match(/../g).map((v) => parseInt(v, 16));
    }

    if (!raw.length || raw.length + (appendCRC ? 2 : 0) > 256) {
        throw Error("线上数据应为 1 到 256 字节");
    }
    if (appendCRC) {
        raw.push(...crc(raw));
    }
    return { name: entry.name, type, data, newline, crc: appendCRC, hex: str(raw) };
}

const frameAdapter = {
    key: port + ".frames.v1",
    file: port.toUpperCase() + "-frames.json",
    validate: serialPreset,
    capture(name) {
        // RTU 组帧器输出的校验单独记下, 继续编辑 HEX 时可自动重算.
        const request = payload().request;
        return {
            name,
            type: tab === "text" ? "text" : "hex",
            data: tab === "text" ? $("data").value : request.Data,
            crc: request.CRC,
            newline: tab === "text" && $("newline").checked,
        };
    },
    load(frame) {
        selectTab(frame.type);
        $("data").value = frame.data;
        $("crc").checked = frame.crc;
        $("newline").checked = frame.newline;
        preview();
        $("data").focus();
        msg("已载入「" + frame.name + "」。");
    },
    describe(frame) {
        const data = frame.type === "text" ? "字符串 · " + frame.data : "HEX · " + frame.data;
        return data + (frame.newline ? " + CRLF" : "") + (frame.crc ? " + CRC16" : "");
    },
    send(frame) {
        return sendOnce({ Data: frame.hex });
    },
    refresh: check,
};

preview();
act(() => sync(true)).then(tick);
