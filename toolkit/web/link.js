"use strict";

const pinModeLabels = {
    input: "高阻输入",
    "od-low": "开漏拉低",
    "od-release": "开漏释放",
    pullup: "上拉输入",
    low: "输出低",
    high: "输出高",
    bus: "外设占用",
    pwm: "PWM",
    dac: "DAC",
    scope: "时序输出",
    tx: "TTL TX",
    rx: "TTL RX",
};

// 对应 timing.c 的 acquire 和 app_buffer_alloc. 数字同组只占一列,
// 模拟有几路就留几列. 触发要把采样环补成整块并额外留两块.
function captureBudget(memory, points, lanes, hz, triggered = false, record = false) {
    let stride = points;
    if (triggered) {
        const block = Math.min(Math.floor(hz / 500) + 1, Math.floor(32 / lanes));
        stride = (Math.ceil(points / block) + 2) * block;
    }
    const pages = record ? 0 : 36 + 16 * Math.ceil((points * lanes) / 700);
    const descriptors = 48 + (lanes > 2 ? lanes * 16 : 0);
    const bytes = descriptors + pages + 4 * Math.ceil((stride * lanes) / 2);
    const allocation = 8 + 8 * Math.ceil(bytes / 8);
    const fits =
        !memory || (memory.FreeBytes >= bytes + 1024 && memory.LargestFreeBytes >= allocation);
    return { allocation, fits };
}

// 六个页面共用同一个配网窗口. 第一页选主机要连的目标, 第二页始终改串口上的板子.
function networkPanel() {
    const dialog = document.getElementById("network");
    dialog.innerHTML = `
        <div class="netTop">
            <h2>网络设置</h2>
            <button id="dismiss">关闭</button>
        </div>
        <div class="netTabs">
            <button id="connectTab" aria-pressed="true">连接设备</button>
            <button id="stationTab" aria-pressed="false">板端 WiFi</button>
        </div>
        <div id="hostPanel">
            <p>选择上位机要连接的设备。更改板子的地址或热点，请切到「板端 WiFi」。</p>
            <div class="address">
                <input id="ip" aria-label="设备 IP" placeholder="设备 IP" inputmode="decimal">
                <button id="findBoard">自动发现</button>
            </div>
            <p role="status" id="networkResult"></p>
            <div class="networkActions"><button class="primary" id="connect">连接</button></div>
        </div>
        <div id="stationPanel" hidden>
            <p>操作主机串口直连的板子。保存时 WiFi 会短暂断开，请先停止 Flash 记录。</p>
            <div class="netInfo">
                <div>
                    <strong id="wifiName">读取板端状态</strong>
                    <small id="wifiAddress"></small>
                    <small id="wifiRoute"></small>
                    <small id="wifiRadio"></small>
                </div>
                <button id="wifiRead">刷新</button>
            </div>
            <form id="wifiIPv4">
                <div class="netTop">
                    <label for="wifiMode">地址分配</label>
                    <select id="wifiMode">
                        <option value="dhcp">自动获取 · DHCP</option>
                        <option value="static">固定 IP</option>
                    </select>
                </div>
                <div class="netFields" id="wifiFields" hidden>
                    <label>板端 IPv4<input id="wifiIP" inputmode="decimal" required></label>
                    <label>默认网关<input id="wifiGateway" inputmode="decimal" required></label>
                    <label>子网掩码<input id="wifiMask" inputmode="decimal" required></label>
                </div>
                <div class="networkActions"><button class="primary" id="wifiApply">保存地址</button></div>
            </form>
            <details id="wifiCredentials">
                <summary>更换热点或密码</summary>
                <form id="wifiJoin" autocomplete="off">
                    <div class="netFields">
                        <label>网络名称 · SSID<input id="wifiSSID" autocomplete="off" required maxlength="32"></label>
                        <label>WiFi 密码<input id="wifiPassword" type="password" autocomplete="new-password" maxlength="64" required></label>
                    </div>
                    <div class="netTop">
                        <label class="inline"><input id="wifiOpen" type="checkbox">开放网络</label>
                        <button id="wifiSave">保存并连接</button>
                    </div>
                    <small>沿用当前地址模式。换网段可先选 DHCP。页面通过 HTTP 提交密码，请在本机或可信局域网使用。</small>
                </form>
            </details>
            <p role="status" id="wifiMessage"></p>
        </div>`;
    return dialog;
}

function setupStation(dialog, links, showHost) {
    const el = (id) => dialog.querySelector("#" + id);
    const mode = el("wifiMode");
    const password = el("wifiPassword");
    const open = el("wifiOpen");
    const message = el("wifiMessage");
    const fields = ["IP", "Gateway", "Mask"];
    function updateFields() {
        el("wifiFields").hidden = mode.value !== "static";
        for (const key of fields) el("wifi" + key).disabled = mode.value !== "static";
        password.disabled = open.checked;
        if (open.checked) password.value = "";
    }
    mode.onchange = open.onchange = updateFields;
    function display(s) {
        const label = { static: "固定 IP", dhcp: "DHCP", unknown: "等待地址" }[s.Mode];
        el("wifiName").textContent = s.Connected
            ? s.SSID + " · " + s.RSSI + " dBm · 信道 " + s.Channel
            : "未连接热点";
        el("wifiAddress").textContent =
            label + " · " + s.IP + (s.Listening ? " · TCP 已开启" : " · TCP 已关闭");
        el("wifiRoute").textContent = "网关 " + s.Gateway + " · 掩码 " + s.Mask;
        el("wifiRadio").textContent = "MAC " + s.MAC;
        mode.value = s.Mode === "static" ? "static" : "dhcp";
        for (const key of fields) el("wifi" + key).value = s[key] === "0.0.0.0" ? "" : s[key];
        if (s.SSID) el("wifiSSID").value = s.SSID;
    }
    async function send(request) {
        const writing = request.Action !== "status";
        message.className = "";
        message.textContent = writing ? "正在保存并验证新连接…" : "正在从串口读取…";
        const controls = dialog.querySelectorAll("input,button,select");
        controls.forEach((c) => (c.disabled = true));
        try {
            const response = await fetch("/api/wifi", {
                method: "POST",
                headers: { "Content-Type": "application/json" },
                body: JSON.stringify(request),
            });
            if (!response.ok) throw Error((await response.text()).trim());
            const s = await response.json();
            display(s);
            if (writing) links.ip = s.Warning ? "" : s.IP;
            message.textContent =
                s.Warning || (writing ? "已保存，主机已验证 " + s.IP + " 的 APP 连接。" : "");
            if (s.Warning) message.className = "error";
        } catch (e) {
            if (!writing) {
                el("wifiName").textContent = "未读到板端状态";
                for (const id of ["wifiAddress", "wifiRoute", "wifiRadio"]) el(id).textContent = "";
            }
            message.className = "error";
            message.textContent = e.message;
        } finally {
            controls.forEach((c) => (c.disabled = false));
            updateFields();
        }
    }
    function clearPassword() {
        password.value = "";
        open.checked = false;
        updateFields();
    }
    function selectTab(station) {
        el("hostPanel").hidden = station;
        el("stationPanel").hidden = !station;
        el("stationTab").setAttribute("aria-pressed", String(station));
        el("connectTab").setAttribute("aria-pressed", String(!station));
        clearPassword();
        if (station) {
            el("wifiCredentials").open = false;
            send({ Action: "status" });
        } else showHost();
    }
    el("stationTab").onclick = () => selectTab(true);
    el("connectTab").onclick = () => selectTab(false);
    el("wifiRead").onclick = () => send({ Action: "status" });
    el("wifiIPv4").onsubmit = (event) => {
        event.preventDefault();
        const req = { Action: mode.value };
        if (mode.value === "static")
            for (const key of fields) req[key] = el("wifi" + key).value.trim();
        send(req);
    };
    el("wifiJoin").onsubmit = (event) => {
        event.preventDefault();
        const req = { Action: "join", SSID: el("wifiSSID").value, Password: password.value };
        password.value = "";
        send(req);
    };
    dialog.onclose = clearPassword;
    return selectTab;
}

// 首次使用跟随服务端的默认连接. 同一标签页里切换工具时保留用户选择.
async function setupLink() {
    const selector = document.getElementById("transport");
    const dialog = networkPanel();
    const address = document.getElementById("ip");
    const find = document.getElementById("findBoard");
    const connect = document.getElementById("connect");
    const result = document.getElementById("networkResult");
    const cancel = document.getElementById("dismiss");
    const reply = await fetch("/api/links");
    if (!reply.ok) {
        throw Error(await reply.text());
    }

    const links = await reply.json();
    const saved = sessionStorage.getItem("ra-link");
    const current = !links.ip || saved === "uart" ? "uart" : "tcp";
    selector.add(new Option(links.uart, "uart"));
    selector.add(new Option(links.tcp, "tcp"));
    selector.disabled = false;
    selector.value = current;

    function switchTo(link) {
        sessionStorage.setItem("ra-link", link);
        location.reload();
    }

    const selectTab = setupStation(dialog, links, () => {
        address.value = links.ip || "";
        result.className = "";
        result.textContent = links.ip ? "当前设备 " + links.ip : "";
    });
    function openSettings(station = false) {
        dialog.showModal();
        selectTab(station);
    }

    selector.onchange = () => {
        if (selector.value === "tcp" && !links.ip) {
            selector.value = current;
            openSettings();
            return;
        }
        switchTo(selector.value);
    };

    const hostControls = dialog.querySelectorAll(
        "#hostPanel button, #ip, .netTabs button, #dismiss",
    );
    async function setAddress(ip) {
        result.textContent = ip === "auto" ? "正在查找并连接设备…" : "正在连接设备…";
        result.className = "";
        for (const button of hostControls) button.disabled = true;
        try {
            const response = await fetch("/api/links", {
                method: "POST",
                headers: { "Content-Type": "application/json" },
                body: JSON.stringify({ ip }),
            });
            if (!response.ok) {
                throw Error((await response.text()).trim());
            }
            switchTo("tcp");
        } catch (e) {
            result.textContent = e.message;
            result.className = "error";
        } finally {
            for (const button of hostControls) button.disabled = false;
        }
    }

    document.getElementById("settings").onclick = () => openSettings();
    find.onclick = () => setAddress("auto");
    connect.onclick = () => setAddress(address.value.trim());
    cancel.onclick = () => dialog.close();
    dialog.oncancel = (e) => {
        if (cancel.disabled) {
            e.preventDefault();
        }
    };
    const url = new URL(location.href);
    if (url.searchParams.get("wifi") === "1") {
        // 外部链接直达配网. 之后切换连接重载页面时, 不再弹一次.
        url.searchParams.delete("wifi");
        history.replaceState(history.state, "", url);
        openSettings(true);
    }
    return current;
}

const activeLink = setupLink();

// 已在途的操作仍绑定原接口, 切换时不自动转发或重发.
async function boardAPI(path, params, signal) {
    const link = await activeLink;
    const response = await fetch("/api/" + path, {
        signal,
        method: "POST",
        headers: {
            "Content-Type": "application/json",
            "X-RA-Link": link,
        },
        body: JSON.stringify(params),
    });
    if (!response.ok) {
        throw Error((await response.text()).trim());
    }
    return response.json();
}

// 两个调试页共用这个窗口. 只在打开和手动刷新时查询, 不挤占总线读取带宽.
function setupMemory() {
    const dialog = document.createElement("dialog");
    dialog.id = "memoryDialog";
    dialog.setAttribute("aria-labelledby", "memoryTitle");
    dialog.innerHTML = `
        <h2 id="memoryTitle">APP 内存</h2>
        <p role="status"></p>
        <div hidden>
            <progress aria-label="FreeRTOS 堆占用"></progress>
            <dl></dl>
            <small>最低值从上次复位算起。外设缓冲已计入堆占用。</small>
        </div>
        <form method="dialog" class="networkActions">
            <button>关闭</button>
            <button type="button" class="primary">刷新</button>
        </form>`;
    document.body.append(dialog);

    const refresh = dialog.querySelector(".primary");
    const note = dialog.querySelector("p");
    const details = dialog.querySelector("div");
    const bar = dialog.querySelector("progress");
    const list = dialog.querySelector("dl");
    const bytes = (n) => n.toLocaleString("zh-CN") + " B";

    function row(label, value) {
        const term = document.createElement("dt");
        const data = document.createElement("dd");
        term.textContent = label;
        data.textContent = value;
        list.append(term, data);
    }

    async function load() {
        if (refresh.disabled) return;
        refresh.disabled = true;
        note.textContent = "正在查询板端内存…";
        note.className = "";
        try {
            const m = await boardAPI("memory", {});
            bar.max = m.HeapBytes;
            bar.value = m.HeapBytes - m.FreeBytes;
            note.textContent = "FreeRTOS 堆已用 " + bytes(bar.value) + " / " + bytes(bar.max);
            list.replaceChildren();
            row("当前空闲", bytes(m.FreeBytes));
            row("最低空闲", bytes(m.MinFreeBytes));
            row("最大连续空闲块", bytes(m.LargestFreeBytes));
            row("空闲块数", m.FreeBlocks);
            row("分配 / 释放次数", m.Allocations + " / " + m.Frees);
            row("APP 任务栈最低空闲", bytes(m.AppStackMinFreeBytes));
            row("CAN 缓冲", bytes(m.CANBytes));
            row("RS-485 缓冲", bytes(m.RS485Bytes));
            row("TTL 缓冲", bytes(m.TTLBytes));
            row("记录缓冲", bytes(m.LogBytes));
            details.hidden = false;
        } catch (e) {
            details.hidden = true;
            note.className = "error";
            note.textContent = e.message;
        } finally {
            refresh.disabled = false;
        }
    }

    refresh.onclick = load;
    document.getElementById("memory").onclick = () => {
        details.hidden = true;
        dialog.showModal();
        load();
    };
}

setupMemory();

// 第一行在任务组之间切换. 第二行只放本组工具, 保留独立网址和浏览器前进后退.
function archiveURL() {
    const query = new URLSearchParams(location.search);
    return query.has("session") || query.get("flash") === "1";
}
function navigation() {
    const groups = [
        [
            "工作台",
            [
                ["设备面板", "/"],
                ["多窗口", "/workspace.html"],
                ["资源", "/workspace.html?view=resources"],
                ["引脚图", "/bench.html#pins"],
                ["多路监视", "/bench.html#live"],
            ],
        ],
        [
            "通信",
            [
                ["CAN", "/can.html"],
                ["RS-485", "/rs485.html"],
                ["TTL", "/rs485.html?port=ttl"],
                ["I²C 主机", "/#i2c"],
                ["I²C 从机", "/#i2cSlave"],
                ["SPI 主机", "/#spi"],
                ["SPI 从机", "/#spiSlave"],
            ],
        ],
        [
            "信号",
            [
                ["示波器", "/studio.html"],
                ["逻辑分析仪", "/studio.html?mode=logic"],
                ["逻辑长记录", "/studio.html?mode=logic&flash=1"],
                ["定时采集", "/#analog"],
                ["多路慢速", "/#trendADC"],
                ["模拟输出", "/#dac"],
                ["PWM", "/#pwm"],
                ["逻辑采集", "/#scope"],
                ["数字发生器", "/#pattern"],
                ["输入捕获", "/#meter"],
            ],
        ],
        [
            "自动化",
            [
                ["主机流程", "/bench.html#run"],
                ["板端规则", "/#rule"],
            ],
        ],
        [
            "存储",
            [
                ["采集记录", "/bench.html#log"],
                ["ESP 文件", "/#files"],
                ["配置与运行记录", "/#profile"],
            ],
        ],
    ];
    const main = document.querySelector("nav.pages");
    const sub = document.createElement("nav");
    sub.className = "sections";
    sub.setAttribute("aria-label", "当前工具组");
    main.closest("header").after(sub);
    function show() {
        let url = location.pathname + location.search;
        if (location.pathname === "/bench.html")
            url = location.pathname + (location.hash || "#pins");
        else if (
            location.pathname === "/studio.html" &&
            new URLSearchParams(location.search).get("mode") === "logic"
        )
            url = "/studio.html?mode=logic" + (archiveURL() ? "&flash=1" : "");
        else if (url === "/") url += location.hash;
        const selected = groups.find((g) => g[1].some((t) => t[1] === url)) || groups[0];
        function link(text, to, active) {
            const el = document.createElement("a");
            el.textContent = text;
            el.href = to;
            if (active) el.setAttribute("aria-current", "page");
            return el;
        }
        main.replaceChildren(...groups.map((g) => link(g[0], g[1][0][1], g === selected)));
        sub.replaceChildren(...selected[1].map((t) => link(t[0], t[1], url === t[1])));
    }
    show();
    window.addEventListener("hashchange", show);
}
navigation();
