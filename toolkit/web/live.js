"use strict";
// 两个窗口各自取一条队列. 串口与 WiFi 共用同一份板端数据, 状态刷新不消费队列.
function makeMonitor(api, notice) {
    const get = (id) => document.getElementById(id);
    const el = (tag, text, cls = "") => {
        const e = document.createElement(tag);
        e.textContent = text;
        e.className = cls;
        return e;
    };
    const panes = Array.from(document.querySelectorAll(".scope"), (root) => ({
        select: root.querySelector("select"),
        clear: root.querySelector("button"),
        lines: root.querySelector(".lines"),
        foot: root.querySelector("p"),
        count: 0,
        key: "",
    }));
    let channels = [],
        watching = false,
        visible = false,
        generation = 0,
        timer,
        pending = false,
        last = 0,
        log;
    const option = (pane) => channels.find((ch) => ch.key === pane.key);
    function update() {
        for (const pane of panes) {
            const source = option(pane);
            for (const item of pane.select.options) {
                item.disabled =
                    !!item.value && panes.some((p) => p !== pane && p.key === item.value);
            }
            pane.foot.textContent = !source
                ? "选择运行中的通道"
                : (watching ? "正在读取" : "读取已停止") +
                  " · 本窗口 " +
                  pane.count +
                  " 条 · " +
                  (source.key === "can" ? "CAN 启动后" : "开机后") +
                  "秒数 · 保留最近 300 条";
        }
        const none = !panes.some(option);
        if (none) watching = false;
        get("liveWatch").disabled = none;
        get("liveWatch").textContent = watching ? "停止读取" : "开始读取";
    }
    function clear(pane) {
        pane.lines.replaceChildren();
        pane.count = 0;
        update();
    }
    for (const p of panes) {
        p.select.onchange = () => {
            p.key = p.select.value;
            clear(p);
        };
        p.clear.onclick = () => clear(p);
    }
    function installSources(next) {
        const first = !channels.some((c) => c.running);
        const changed =
            JSON.stringify(channels.map((c) => [c.key, c.running])) !==
            JSON.stringify(next.map((c) => [c.key, c.running]));
        channels = next;
        if (!changed) return;
        const active = channels.filter((c) => c.running);
        panes.forEach((p, i) => {
            p.select.replaceChildren(
                new Option("不显示", ""),
                ...active.map((c) => new Option(c.label, c.key)),
            );
            // 已选端口换了复用位置就停止取数, 不自动跟随到新接线.
            const key = first
                ? active[i]?.key || ""
                : active.some((c) => c.key === p.key)
                  ? p.key
                  : "";
            if (p.key !== key) {
                p.key = key;
                clear(p);
            }
            p.select.value = key;
        });
        update();
    }
    function cards(can, ports, mem, s) {
        const next = [
            {
                key: "can",
                label: "CAN",
                detail: can.Running ? mem.CANBytes / 24 + " 帧实时队列" : "配置 CAN",
                running: can.Running,
                href: "/can.html",
                path: "read",
                args: {},
                status: can,
                bit: 1,
            },
        ];
        for (const p of ports) {
            const ttl = p.Kind === "ttl";
            const key = ttl ? "r" + p.Route : p.Kind + p.SCI;
            const pins = [p.Lines !== "rx" ? p.TXPin : "", p.Lines !== "tx" ? p.RXPin : ""].filter(
                Boolean,
            );
            const serial = p.Kind === "rs485" ? "RS-485" : "TTL";
            const route = p.Running ? p.Route : { 0: 0, 3: 2, 9: 1 }[p.SCI];
            next.push({
                key,
                label: "SCI" + p.SCI + (p.Running ? " · " + serial : ""),
                detail: p.Running
                    ? [pins.join(" / "), p.Baud + " " + p.Bits + p.Parity + p.Stop]
                          .filter(Boolean)
                          .join(" · ")
                    : "配置 TTL",
                running: p.Running,
                href: p.Kind === "rs485" ? "/rs485.html" : "/rs485.html?port=ttl#r" + route,
                path: p.Kind + "/read",
                args: ttl ? { TXPin: p.TXPin, RXPin: p.RXPin } : {},
                status: p,
                bit: ttl ? 4 : 2,
            });
        }
        const container = get("channels");
        container.replaceChildren(
            ...next.map((c) => {
                const a = el("a", "");
                a.href = c.href;
                const name = el("div", "", "row");
                const recording = c.running && s.Sources & c.bit;
                name.append(
                    el("b", c.label),
                    el("span", "", "grow"),
                    el(
                        "small",
                        recording ? "● 记录中" : c.running ? "运行中" : "空闲",
                        recording ? "good" : c.running ? "tx" : "",
                    ),
                );
                const v = c.status;
                const loss = c.key === "can" ? v.LiveLost : v.Lost;
                const errors =
                    c.key === "can"
                        ? v.Overflow + v.Failed + v.Missed
                        : v.Errors + v.Overrun + v.Skipped;
                const traffic = el("div", "", "traffic");
                traffic.title = c.key === "can" ? "收发帧数" : "收发字节数";
                traffic.append(el("span", "RX " + v.RX, "rx"), el("span", "TX " + v.TX, "tx"));
                const diag = el(
                    "small",
                    c.running ? "实时丢弃 " + loss + " · 异常 " + errors : "点击配置",
                    errors ? "error" : "",
                );
                a.append(name, el("small", c.detail), traffic, diag);
                return a;
            }),
        );
        installSources(next);
        get("liveHeap").textContent = "可用堆 " + mem.FreeBytes.toLocaleString() + " B";
        get("liveFlash").textContent = s.Fault
            ? "Flash 故障"
            : s.Sources
              ? "Flash 记录中"
              : "Flash 已停止";
        get("liveFlash").className = s.Fault ? "error" : s.Sources ? "good" : "";
        get("liveHealth").textContent =
            s.Records + " 条 · 待写 " + s.PendingBytes + " B · 丢弃 " + s.Dropped;
        get("liveHealth").className = s.Dropped ? "error" : "";
        get("liveRecord").textContent = s.Sources ? "停止并写入" : "开启全部记录";
        get("liveRecord").disabled = !!s.Fault || (!s.Sources && s.Blocks >= s.Capacity);
        log = s;
    }
    async function sync(id) {
        const ports = await api("ttl/list");
        const can = await api("status");
        const mem = await api("memory");
        const s = await api("log/status");
        if (id === generation) {
            cards(can, ports, mem, s);
            last = Date.now();
        }
    }
    function append(pane, r, can) {
        const time = can ? (r.Micros / 1e6).toFixed(6) : r.Time;
        const line = el("div", "", "sample");
        line.append(
            el("span", time),
            el("b", r.Direction, r.Direction.toLowerCase()),
            el("code", can ? r.ID + " " + r.Type + " " + r.Data : r.Hex),
        );
        const list = pane.lines;
        const bottom = list.scrollHeight - list.clientHeight - list.scrollTop < 15;
        list.append(line);
        if (list.childElementCount > 300) list.firstChild.remove();
        if (bottom) list.scrollTop = list.scrollHeight;
        ++pane.count;
    }
    async function poll() {
        clearTimeout(timer);
        if (!visible || pending) return;
        const id = generation;
        let delay = 180;
        pending = true;
        try {
            if (document.hidden) return;
            if (Date.now() - last > 1600) await sync(id);
            for (const pane of panes) {
                if (!watching || id !== generation) break;
                const source = option(pane);
                if (!source?.running) continue;
                const data = await api(source.path, source.args);
                if (id !== generation || pane.key !== source.key) continue;
                const rows = source.key === "can" ? data : data.Rows;
                for (const r of rows || []) append(pane, r, source.key === "can");
                delay = Math.min(delay, rows?.length ? 5 : 50);
            }
            update();
        } catch (e) {
            if (id === generation) {
                watching = false;
                notice(e);
                update();
            }
            delay = 1800;
        } finally {
            pending = false;
            if (visible) timer = setTimeout(poll, delay);
        }
    }
    get("liveWatch").onclick = () => {
        watching = !watching;
        notice();
        update();
        poll();
    };
    get("liveRecord").onclick = async () => {
        const btn = get("liveRecord");
        btn.disabled = true;
        notice();
        try {
            const active = !!log.Sources;
            log = await api(
                active ? "log/stop" : "log/start",
                active ? {} : { Sources: ["can", "rs485", "ttl", "gpio"] },
            );
        } catch (e) {
            notice(e);
        } finally {
            last = 0;
            btn.disabled = false;
            poll();
        }
    };
    return (show) => {
        visible = show;
        ++generation;
        last = 0;
        clearTimeout(timer);
        if (!show) {
            watching = false;
            return;
        }
        poll();
    };
}
