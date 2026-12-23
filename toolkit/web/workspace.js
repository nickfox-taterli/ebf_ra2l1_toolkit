"use strict";
const byId = (id) => document.getElementById(id);
const make = (tag, text = "", css = "") => {
    const e = document.createElement(tag);
    e.textContent = text;
    e.className = css;
    return e;
};
const resourceView = location.search === "?view=resources";
const pages = {
    示波器: "/studio.html",
    逻辑分析仪: "/studio.html?mode=logic",
    逻辑长记录: "/studio.html?mode=logic&flash=1",
    GPIO: "/bench.html#pins",
    监视: "/bench.html#live",
    CAN: "/can.html",
    "RS-485": "/rs485.html",
    TTL: "/rs485.html?port=ttl",
    资源: "/workspace.html?view=resources",
    多路慢速: "/#trendADC",
    模拟输出: "/#dac",
    PWM: "/#pwm",
    数字发生器: "/#pattern",
    输入捕获: "/#meter",
    "I²C 主机": "/#i2c",
    "SPI 主机": "/#spi",
    "I²C 从机": "/#i2cSlave",
    "SPI 从机": "/#spiSlave",
    板端规则: "/#rule",
    主机流程: "/bench.html#run",
    设备面板: "/",
};
function statusText(text, ok = true) {
    byId("link").textContent = ok ? "已连接" : "连接异常";
    byId("link").classList.toggle("good", ok);
    byId("status").textContent = text;
}
const row = (name, text, query) => {
    const div = make("div", "", "row");
    const title = make(query ? "a" : "b", name + (query ? " ↗" : ""));
    if (query) {
        title.href = "/bench.html?" + query + "#pins";
        title.target = "_blank";
    }
    div.append(title, make("span", "", "grow"), make("span", text));
    return div;
};
let fetching = false;
async function refreshResources() {
    if (fetching) return;
    fetching = true;
    try {
        const { Memory: m, Pins: p, Resources: r } = await boardAPI("lab/capabilities", {});
        const cards = [
            ["空闲堆", m.FreeBytes + " B", "总堆 " + m.HeapBytes + " B"],
            ["最大连续块", m.LargestFreeBytes + " B", "最低空闲 " + m.MinFreeBytes + " B"],
            [
                "主任务栈最低空闲",
                m.AppStackMinFreeBytes + " B",
                "活动分配 " + (m.Allocations - m.Frees),
            ],
            [
                "已用中断槽",
                r.Events.length + " / 32",
                "DTC 接管 " + r.Events.filter((e) => e.DTC).length + " 路",
            ],
        ];
        byId("summary").replaceChildren(
            ...cards.map(([title, v, detail]) => {
                const card = make("div", title);
                card.append(make("b", v), make("small", detail));
                return card;
            }),
        );
        const owners = p
            .filter((v) => !["input", "fixed"].includes(v.Mode))
            .map((v) =>
                row(v.Name + " · " + v.Pin, pinModeLabels[v.Mode] || v.Mode, "pin=" + v.Pin),
            );
        byId("owners").replaceChildren(...(owners.length ? owners : [make("p", "扩展口均空闲")]));
        byId("timers").replaceChildren(
            ...r.Timers.map((v, i) =>
                row("GPT" + i, v, [1, 2, 4, 5, 7, 8].includes(i) ? "pins=GPT" + i : ""),
            ),
        );
        byId("events").replaceChildren(
            ...r.Events.map((o) => row("IRQ" + o.IRQ + " · " + o.Event, o.DTC ? "DTC" : "CPU")),
        );
        const activity = r.TriggeredCaptureActive
            ? "触发采集中"
            : r.Capture
              ? "采集器已占用"
              : "采集器空闲";
        statusText(activity + " · 最近更新 " + new Date().toLocaleTimeString() + " · 每 2 秒刷新");
    } catch (e) {
        statusText(e.message, false);
    } finally {
        fetching = false;
    }
}
function workspace() {
    const layout = byId("layout"),
        panes = byId("panes");
    const state = { layout: "2", windows: ["示波器", "GPIO", "监视", "资源"] };
    try {
        const saved = JSON.parse(localStorage.getItem("ra-desk"));
        if (saved && Array.isArray(saved.windows) && ["1", "2", "3", "4"].includes(saved.layout)) {
            state.layout = saved.layout;
            state.windows = state.windows.map((v, i) =>
                Object.hasOwn(pages, saved.windows[i]) ? saved.windows[i] : v,
            );
        }
    } catch {}
    const save = () => localStorage.setItem("ra-desk", JSON.stringify(state));
    function add(i) {
        const card = make("article"),
            bar = make("div", "", "row"),
            sel = make("select"),
            link = make("a", "单独打开 ↗"),
            frame = make("iframe"),
            full = make("button", "全屏");
        frame.name = "ra-pane-" + i;
        sel.setAttribute("aria-label", "窗口 " + (i + 1));
        for (const key of Object.keys(pages)) sel.add(new Option(key, key));
        link.target = "_blank";
        link.rel = "noopener";
        full.onclick = () =>
            document.fullscreenElement ? document.exitFullscreen() : card.requestFullscreen();
        card.onfullscreenchange = () =>
            (full.textContent = document.fullscreenElement ? "退出" : "全屏");
        const load = () => {
            state.windows[i] = sel.value;
            frame.title = sel.value;
            link.href = frame.src = pages[sel.value];
            save();
        };
        sel.onchange = load;
        sel.value = state.windows[i];
        load();
        const refresh = make("button", "更新");
        refresh.title = "同步本窗口的板端状态";
        refresh.onclick = () => frame.contentDocument?.getElementById("sync")?.click();
        bar.append(sel, make("span", "", "grow"), link, refresh, full);
        card.append(bar, frame);
        panes.append(card);
    }
    layout.value = state.layout;
    layout.onchange = () => {
        const count = Number(layout.value);
        while (panes.children.length > count) panes.lastChild.remove();
        while (panes.children.length < count) add(panes.children.length);
        panes.dataset.layout = state.layout = layout.value;
        save();
    };
    layout.onchange();
    byId("sync").onclick = () => location.reload();
    boardAPI("memory", {})
        .then(() => statusText("自动记忆布局 · 同一队列请只在一处读取"))
        .catch((e) => statusText(e.message, false));
}
if (resourceView) {
    byId("layoutLabel").hidden = byId("panes").hidden = true;
    byId("resources").hidden = false;
    byId("deskTitle").textContent = document.title = "板端资源";
    byId("sync").onclick = refreshResources;
    refreshResources();
    setInterval(() => {
        if (!document.hidden) refreshResources();
    }, 2000);
} else workspace();
