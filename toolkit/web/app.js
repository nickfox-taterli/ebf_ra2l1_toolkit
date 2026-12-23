"use strict";
const $ = (id) => document.getElementById(id);
const $$ = (selector) => document.querySelectorAll(selector);
const hex = (n) => n.toString(16).toUpperCase();
const pad = (n) => String(n).padStart(2, "0");
const modes = { normal: "正常", listen: "只听", off: "停止" };
let action = "send",
    stats,
    profile,
    watching = false,
    paused = false,
    busy = false,
    linked = false;
let rows = [],
    seq = 0,
    revision = 0,
    lastStatus = 0,
    lastConfig = 0,
    lastRender = 0,
    changed = false;
for (const rate of [20, 25, 50, 80, 100, 125, 200, 250, 500, 1000]) {
    $("rate").add(new Option(rate + " kbit/s" + (rate <= 50 ? " · 连发可能出错" : ""), rate, false, rate === 500));
}
for (let i = 1; i <= 6; i++) {
    $("slot").add(new Option("槽 " + pad(i), i));
}

function value(id, base = 10) {
    const s = $(id).value.trim();
    if (!(base === 16 ? /^(?:0x)?[\da-f]{1,8}$/i : /^\d+$/).test(s)) {
        throw Error("请检查数值和十六进制格式");
    }
    return parseInt(s, base);
}

function message(text, err = false) {
    $("message").textContent = text;
    $("message").classList.toggle("error", err);
}

function api(cmd, p = {}) {
    return boardAPI(cmd, p);
}

function controls() {
    const running = !!stats?.Running;
    for (const id of ["sync", "start", "stop", "watch", "send", "cancel"]) {
        $(id).disabled = busy || (!linked && id !== "sync");
    }
    $("stop").disabled ||= !running;
    $("depth").disabled = busy || running;
    $("send").disabled ||= !running || profile?.Mode === "listen";
    for (const button of $$(".sendFrame")) {
        button.disabled = $("send").disabled;
    }
    $("cancel").disabled ||= !running;
    $("watch").textContent = watching ? "停止读取" : "开始读取";
    $("pause").disabled = !watching;
    $("pause").textContent = paused ? "继续刷新" : "暂停刷新";
    $("link").textContent = linked ? "已连接" : "未连接";
    $("link").classList.toggle("good", linked);
}

function setAction(a) {
    action = a;
    for (const b of $$(".seg button")) {
        b.classList.toggle("selected", b.dataset.action === a);
    }
    for (const k of ["task", "period", "reply"]) {
        const hide =
            k === "task" ? a === "send" : k === "period" ? a !== "every" : a !== "reply";
        for (const el of $$("." + k)) {
            el.hidden = hide;
        }
    }
    $("cancel").hidden = a === "send";
    $("send").classList.toggle("both", a === "send");
    $("send").textContent = { send: "发送", every: "设置周期任务", reply: "设置应答" }[a];
    slots();
}

function frameType() {
    const remote = $("type").value === "rtr";
    $("payload").hidden = remote;
    $("remote").hidden = !remote;
}

function loadSlot(i, j) {
    const template = j && slotTemplate(j);
    editFrame(template);
    if (template) {
        loadCan(template);
        return;
    }

    $("encoding").value = "hex";
    $("slot").value = i;
    if (j) {
        const [id, data] = j.Frame.split("#");
        $("format").value = id.length === 8 ? "ext" : "std";
        $("id").value = id;
        $("type").value = data.startsWith("R") ? "rtr" : "data";
        if (data.startsWith("R")) {
            $("dlc").value = data.slice(1);
        } else {
            $("data").value = (data.match(/../g) || []).join(" ");
        }
        $("count").value = j.Count;
        $("step").value = hex(j.Step);
        if (j.Trigger) {
            $("trigger").value = j.Trigger;
        } else {
            $("period").value = j.Period;
        }
        frameType();
        setAction(j.Trigger ? "reply" : "every");
    } else {
        setAction(action === "send" ? "every" : action);
    }
    showByteCount();
    message("已载入槽 " + pad(i) + "。点击设置后写入板端。");
}

// 配置里留着任务参数, 运行状态单独看 Active 位图. 次数用完后还能点开编辑.
function slots() {
    if (!profile || !stats) {
        return;
    }
    const buttons = [];
    let count = 0;
    for (let i = 1; i <= 6; i++) {
        const j = profile.Jobs.find((v) => v.Slot === i);
        const active = !!(stats.Active & (1 << (i - 1)));
        if (active) {
            count++;
        }
        const b = document.createElement("button"),
            n = document.createElement("b"),
            s = document.createElement("span");
        n.textContent = pad(i);
        s.textContent = j
            ? (j.Trigger
                  ? j.Trigger + " → " + j.Frame.split("#")[0]
                  : j.Frame.split("#")[0] + " · " + j.Period + " ms") +
              (active ? "" : " · 停止")
            : "空闲";
        const template = j && slotTemplate(j);
        if (template) {
            s.textContent = template.name + " · " + s.textContent;
        }
        b.title = j ? j.Frame + " · " + (j.Count || "持续") : "配置新任务";
        b.classList.toggle("active", active);
        b.classList.toggle("current", action !== "send" && i === Number($("slot").value));
        b.append(n, s);
        b.onclick = () => loadSlot(i, j);
        buttons.push(b);
    }
    $("slots").replaceChildren(...buttons);
    $("nJobs").textContent = count + " / 6 运行中";
}

function update(s, c = profile) {
    const dirty = stats?.Active !== s.Active || JSON.stringify(c) !== JSON.stringify(profile);
    stats = s;
    profile = c;
    linked = true;
    const error = s.Passive || s.BusOff;
    $("state").textContent = !s.Running
        ? "已停止"
        : s.BusOff
          ? "Bus Off"
          : s.Passive
            ? "被动错误"
            : "运行中";
    $("state").className = "led " + (error ? "error" : s.Running ? "good" : "");
    $("start").textContent = s.Running ? "重新启动" : "启动 CAN";
    $("actual").textContent = c.Rate ? modes[c.Mode] + " · " + c.Rate + " kbit/s" : "未配置";
    $("rx").textContent = s.RX;
    $("tx").textContent = s.TX;
    $("errors").textContent = "TEC " + s.TEC + "　REC " + s.REC;
    $("errors").classList.toggle("error", !!(s.TEC || s.REC));
    $("loss").textContent = "溢出 " + s.Overflow + "　实时丢失 " + s.LiveLost;
    $("loss").classList.toggle("error", !!(s.Overflow || s.LiveLost));
    $("failed").textContent = "失败 " + s.Failed + "　错过 " + s.Missed;
    $("failed").classList.toggle("error", !!(s.Failed || s.Missed));
    const t = Math.floor(s.MS / 1000);
    $("uptime").textContent = [Math.floor(t / 3600), Math.floor(t / 60) % 60, t % 60]
        .map(pad)
        .join(":");
    if (dirty) {
        slots();
    }
    controls();
}

function select(id, n, suffix) {
    if (!Array.from($(id).options).some((o) => o.value === String(n))) {
        $(id).add(new Option(n + suffix, n));
    }
    $(id).value = n;
}

async function sync() {
    const info = await api("info");
    $("device").textContent = info.role + " v" + info.version;
    $("device").title = info.size + " B";
    const c = await api("config"),
        s = await api("status");
    if (c.Mode !== "off") {
        $("mode").value = c.Mode;
        $("depth").value = c.Depth;
        select("rate", c.Rate, " kbit/s");
        select("timeout", c.Timeout, " ms");
        $("accept").value = hex(c.Accept);
        $("mask").value = hex(c.Mask);
    }
    update(s, c);
    lastStatus = Date.now();
    lastConfig = lastStatus;
}

function filter() {
    const dir = $("direction").value,
        q = $("filter").value.trim().replace(/^0x/i, "").replaceAll(" ", "").toUpperCase();
    return rows.filter(
        (r) =>
            (!dir || dir === r.Direction) &&
            (!q || r.ID.includes(q) || r.Data.replaceAll(" ", "").includes(q)),
    );
}

// 表格只画最后 500 行. 导出使用全部筛选结果, 不受这个显示上限影响.
function render() {
    const all = filter(),
        visible = all.slice(-500);
    $("rows").replaceChildren(
        ...visible.map((r) => {
            const tr = document.createElement("tr");
            for (const x of [
                r.Seq,
                r.Direction,
                r.Micros,
                r.Format + " " + r.Type,
                "0x" + r.ID,
                r.DLC,
                r.Data,
            ]) {
                tr.insertCell().textContent = x;
            }
            tr.cells[1].className = r.Direction.toLowerCase();
            return tr;
        }),
    );
    $("empty").hidden = !!visible.length;
    $("emptyText").textContent = rows.length
        ? "没有匹配的报文"
        : watching
          ? "等待读取总线报文"
          : stats?.Running
            ? "点击“开始读取”查看板端报文"
            : "启动 CAN 后开始读取";
    $("result").textContent =
        "显示 " + visible.length + " / " + all.length + "　缓存 " + rows.length;
    if ($("follow").checked) {
        $("scroll").scrollTop = $("scroll").scrollHeight;
    }
    changed = false;
    lastRender = Date.now();
}

function clear() {
    rows = [];
    seq = 0;
    render();
}
let reading = null;

// 暂停只冻结表格, 继续拉取板端队列. 每次读满 10 条就尽快再读一批.
// 用户操作会更新 revision, 让迟到的状态应答无法覆盖刚改好的参数.
async function poll() {
    let delay = 60;
    try {
        if (!busy && linked) {
            const version = revision;
            if (watching) {
                reading = api("read");
                const batch = await reading;
                for (const r of batch) {
                    r.Seq = ++seq;
                    rows.push(r);
                }
                if (rows.length > 20000) {
                    rows.splice(0, rows.length - 20000);
                }
                if (batch.length) {
                    changed = true;
                }
                if (batch.length === 10) {
                    delay = 1;
                }
            }
            if (changed && !paused && Date.now() - lastRender >= 120) {
                render();
            }
            if (watching && version === revision && Date.now() - lastStatus > 750) {
                const s = await api("status");
                const refresh =
                    Date.now() - lastConfig > 4000 ||
                    s.Active !== stats.Active ||
                    s.Running !== stats.Running;
                const c = refresh ? await api("config") : profile;
                if (version === revision) {
                    update(s, c);
                    lastStatus = Date.now();
                    if (refresh) {
                        lastConfig = lastStatus;
                    }
                }
            }
        }
    } catch (e) {
        linked = false;
        watching = false;
        paused = false;
        controls();
        message(e.message + "。重连后点击同步配置。", true);
    } finally {
        reading = null;
        setTimeout(poll, delay);
    }
}

async function act(fn) {
    if (busy) {
        return;
    }
    busy = true;
    revision++;
    controls();
    try {
        if (reading) {
            await reading.catch(() => {});
        }
        await fn();
    } catch (e) {
        message(e.message, true);
    } finally {
        busy = false;
        controls();
    }
}

function download(file, data) {
    const a = document.createElement("a");
    a.href = URL.createObjectURL(data);
    a.download = file;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1500);
}

function txFrame() {
    const id = value("id", 16),
        ext = $("format").value === "ext";
    if (id > (ext ? 0x1fffffff : 0x7ff)) {
        throw Error("ID 超出当前帧格式范围");
    }
    const data = $("type").value === "rtr" ? "R" + value("dlc") : currentData();
    return hex(id).padStart(ext ? 8 : 3, "0") + "#" + data;
}

async function change(a, p = {}, text) {
    await api(a, p);
    if (a === "start") {
        watching = true;
        paused = false;
        clear();
    }
    await sync();
    if (a === "stop") {
        watching = false;
        paused = false;
    }
    message(text);
}

$("sync").onclick = () =>
    act(async () => {
        await sync();
        render();
        message("已同步板端配置。重新启动会清空实时队列和任务。");
    });

$("start").onclick = () =>
    act(() =>
        change(
            "start",
            {
                Mode: $("mode").value,
                Rate: value("rate"),
                Depth: value("depth"),
                Timeout: value("timeout"),
                Accept: value("accept", 16),
                Mask: value("mask", 16),
            },
            "已按当前参数启动。",
        ),
    );

$("stop").onclick = () => act(() => change("stop", {}, "CAN 已停止。"));

$("cancel").onclick = () =>
    act(() => change("cancel", { Slot: value("slot") }, "已清除此槽。"));

$("send").onclick = () =>
    act(async () => {
        const p = { Frame: txFrame() };
        if (action === "send") {
            await api("send", p);
            message("已提交发送，请查看 TX 记录和失败计数。");
            return;
        }
        p.Slot = value("slot");
        p.Count = value("count");
        if (action === "reply") {
            p.Trigger = $("trigger").value;
        } else {
            p.Period = value("period");
            p.Step = value("step", 16);
        }
        await change(action, p, "任务已生效，清除该槽或停止 CAN 可结束任务。");
    });

$("watch").onclick = () => {
    watching = !watching;
    paused = false;
    controls();
    render();
};

$("pause").onclick = () => {
    paused = !paused;
    controls();
    if (!paused) {
        render();
    }
};

$("clear").onclick = clear;
$("direction").onchange = render;
$("filter").oninput = render;
$("follow").onchange = render;
$("slot").onchange = slots;
$("type").onchange = frameType;
for (const b of $$(".seg button")) {
    b.onclick = () => setAction(b.dataset.action);
}

$("csv").onclick = () => {
    const lines = filter().map((r) =>
        [r.Seq, r.Micros, r.Direction, r.ID, r.Format, r.Type, r.DLC, r.Data].join(","),
    );
    download(
        "RA2L1-" + Date.now() + ".csv",
        new Blob(["seq,time_us,direction,id,format,type,dlc,hex\r\n", lines.join("\r\n")], {
            type: "text/csv",
        }),
    );
};
setAction("send");
act(async () => {
    await sync();
    // 打开页面先看状态. 只有主动开始读取时才消费共享队列.
    watching = false;
    render();
    message("重新启动会清空实时队列和任务。切换连接只重新读取配置。");
}).then(poll);
