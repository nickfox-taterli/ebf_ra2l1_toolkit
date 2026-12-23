"use strict";

// 长记录由板端独立运行. 页面只轮询计数, 不把整盘数据装进浏览器内存.
let flashStats,
    recording,
    fetchingLog = false,
    loadingPage,
    beforeBlock = 0;
let catalog = [],
    firstSync = true;
function longTime(sec) {
    if (sec < 60) return duration(sec);
    if (sec < 3600) return fmt(sec / 60, " 分钟");
    return fmt(sec / 3600, " 小时");
}
function logRequest() {
    const Hz = num("logHz"),
        len = num("logLength"),
        unit = num("logUnit");
    const Points = unit ? Math.round(Hz * len * unit) : len;
    if (!Number.isInteger(Hz) || Hz < 1 || Hz > 5000) throw Error("采样率为 1 到 5000 Hz");
    if (!val("logLength") || len < 0 || !Number.isSafeInteger(Points) || (len > 0 && !Points))
        throw Error("请填写记录长度，至少 1 点，填 0 写满");
    return { Hz, Points, FlushSeconds: num("flush"), Pins: config.map((c) => c.pin) };
}
function planLog() {
    if (!flashStats) return;
    $("beginLog").disabled = true;
    $("endLog").disabled = !recording?.Running || fetchingLog;
    const busy = fetchingLog || !!recording?.Running;
    for (const el of document.querySelectorAll("#storage input,#storage select,#lanes .row select"))
        el.disabled = busy;
    $("lanes").inert = busy;
    $("add").inert = busy;
    $("logPlan").classList.remove("warn");
    try {
        if (recording?.Running) {
            text(
                "logPlan",
                recording.Pins.join(" / ") +
                    " · " +
                    recording.Hz +
                    " S/s · 每块 " +
                    recording.PerBlock +
                    " 点",
            );
            return;
        }
        if (flashStats.Fault) throw Error("Flash 记录区异常，请先到采集记录页检查");
        if (flashStats.Sources) throw Error("请先停止其他 Flash 记录");
        const a = logRequest();
        if (!a.Pins.length) throw Error("请先选择通道");
        const per = Math.min(Math.floor(3712 / a.Pins.length), a.FlushSeconds * a.Hz || Infinity);
        const free = flashStats.Capacity - flashStats.Blocks,
            max = free * per;
        const points = a.Points || max;
        if (!free) throw Error("记录区已写满");
        const summary =
            "剩余 " + free + " 块 · 可录 " + longTime(max / a.Hz) + " · 每块 " + per + " 点";
        if (points > max) throw Error(summary + "，最多 " + max + " 点");
        text(
            "logPlan",
            summary +
                "。本段 " +
                longTime(points / a.Hz) +
                "，约 " +
                Math.ceil(points / per) +
                " 块。",
        );
        $("beginLog").disabled = busy || !!loadingPage;
    } catch (e) {
        $("logPlan").classList.add("warn");
        text("logPlan", e.message);
    }
}
function showProgress(s) {
    recording = s;
    $("writeProgress").max = s.Target || 1;
    $("writeProgress").value = s.Received;
    text("state", s.Running ? "记录中" : "已停止");
    $("state").classList.toggle("active", s.Running);
    const message = s.Error === 5 ? "缓冲已满，采集停止" : s.Error ? "写入失败" : "";
    text(
        "logNow",
        s.Hz
            ? [
                  message,
                  "已采 " + s.Received + " / " + s.Target + " 点",
                  "已保存 " + s.Saved + " 点",
                  longTime(s.Received / s.Hz),
              ]
                  .filter(Boolean)
                  .join(" · ")
            : "未开始记录",
    );
    if (!frame)
        text("emptyHint", s.Running ? "记录完成后可按时间读取波形" : "选择记录后点击「读入波形」");
    planLog();
    seekInfo();
}
function chosenRecord() {
    return catalog.find((s) => s.Session === num("sessions"));
}
function seekInfo() {
    const item = chosenRecord();
    const index = item ? Math.round(num("seekTime") * item.Hz) : 0;
    const invalid =
        !item ||
        index < 0 ||
        index >= item.Samples ||
        !val("seekTime") ||
        num("seekTime") < 0 ||
        !Number.isInteger(num("readCount")) ||
        num("readCount") < 1 ||
        num("readCount") > 16384;
    const busy = !!loadingPage || fetchingLog || !!recording?.Running;
    $("loadPage").disabled = busy || invalid;
    $("backPage").disabled = busy || invalid || index === 0;
    $("nextPage").disabled = busy || invalid || index + num("readCount") >= item.Samples;
    $("seek").max = item ? item.Samples - 1 : 0;
    $("seek").value = index;
    for (const id of ["seek", "seekTime", "readCount", "sessions"]) $(id).disabled = busy || !item;
    $("listRefresh").disabled = $("older").disabled = busy;
    $("cancelPage").hidden = !loadingPage;
    let label = "暂无逻辑记录";
    if (recording?.Running) label = "记录在板端进行，停止后可读取。";
    else if (loadingPage) label = "正在从 Flash 读取…";
    else if (item)
        label = invalid
            ? "起点须在记录内，读取点数为 1 到 16384"
            : item.Samples +
              " 点，时长 " +
              longTime(item.Samples / item.Hz) +
              " · 从序号 " +
              index +
              " 读取 · CSV / VCD 导出当前窗口";
    text("seekHint", label);
}
function seekTo(index) {
    const item = chosenRecord();
    $("seekTime").value = item ? Number((Math.max(0, index) / item.Hz).toFixed(8)) : 0;
    seekInfo();
}
async function readWindow(step = 0) {
    const item = chosenRecord();
    if (!item || loadingPage || recording?.Running) return;
    if (step) seekTo(Math.round(num("seekTime") * item.Hz) + step * num("readCount"));
    if ($("loadPage").disabled) return;
    const a = {
        Session: item.Session,
        Start: Math.round(num("seekTime") * item.Hz),
        Samples: num("readCount"),
        Decode: val("decode"),
        Mode: num("mode"),
        Baud: num("baud"),
    };
    loadingPage = new AbortController();
    note();
    planLog();
    seekInfo();
    const start = performance.now();
    try {
        const data = await boardAPI("lab/logicRead", a, loadingPage.signal);
        showFrame(
            data,
            { Pins: data.Channels.map((r) => r.Pin), Samples: data.Samples },
            performance.now() - start,
            false,
        );
        text("actual", "记录 " + a.Session + " · " + data.Hz + " S/s · " + data.Samples + " 点");
        $("wavePins").hidden = false;
        $("wavePins").href =
            "/bench.html?pins=" + data.Channels.map((r) => r.Pin).join(",") + "#pins";
    } catch (e) {
        if (e.name !== "AbortError") note(e.message);
    } finally {
        loadingPage = null;
        planLog();
        seekInfo();
    }
}
async function listRecords(older = false, preferred = 0) {
    const result = await boardAPI("lab/logicList", { Before: older ? beforeBlock : 0 });
    beforeBlock = result.Before;
    $("older").hidden = !beforeBlock;
    catalog = older
        ? catalog.concat(
              result.Sessions.filter((r) => !catalog.some((v) => v.Session === r.Session)),
          )
        : result.Sessions;
    $("sessions").replaceChildren(
        ...catalog.map(
            (r) =>
                new Option(
                    "#" +
                        r.Session +
                        " · " +
                        r.Pins.join("/") +
                        " · " +
                        r.Hz +
                        " Hz · " +
                        longTime(r.Samples / r.Hz),
                    r.Session,
                ),
        ),
    );
    if (preferred && catalog.some((s) => s.Session === preferred)) $("sessions").value = preferred;
    seekTo(0);
}
// 启动和停止只发一次. 若连接中断, 重新读状态来判断实际结果.
async function syncArchive(action = "status") {
    if (fetchingLog || loadingPage) return;
    fetchingLog = true;
    let jump = false;
    try {
        note();
        planLog();
        seekInfo();
        const previous = recording?.Running;
        const s = await boardAPI(
            "lab/" + ({ begin: "logicRecord", end: "logicStop" }[action] || "logicStatus"),
            action === "begin" ? logRequest() : {},
        );
        recording = s;
        if (action !== "poll" || !s.Running) flashStats = await boardAPI("log/status", {});
        if (s.Running && (!previous || action === "status")) {
            $("bank").value = s.Pins[0][1];
            config = s.Pins.map(lane);
            $("logHz").value = s.Hz;
            buildLanes();
        }
        if (!s.Running && (action !== "poll" || previous)) {
            const query = new URLSearchParams(location.search);
            const requested = firstSync ? Number(query.get("session")) : 0;
            await listRecords(
                action === "older",
                requested || (previous || action === "end" ? 0 : num("sessions")),
            );
            if (requested) {
                // 很早的记录可能在列表第二页以外, 按首块直接读出元数据.
                if (!chosenRecord() || chosenRecord().Session !== requested) {
                    const page = await boardAPI("lab/logicList", { Session: requested });
                    const match = page.Sessions.find((v) => v.Session === requested);
                    if (!match) throw Error("记录已变更，请刷新列表");
                    catalog.push(match);
                    $("sessions").add(
                        new Option("#" + requested + " · " + match.Pins.join("/"), requested),
                    );
                    $("sessions").value = requested;
                }
                seekTo(Number(query.get("start")) || 0);
                jump = true;
            }
        }
        firstSync = false;
    } catch (e) {
        note(e.message);
    } finally {
        fetchingLog = false;
        if (recording) showProgress(recording);
    }
    if (jump) await readWindow();
}
function setupArchive() {
    text("title", "逻辑长记录");
    document.title = "RA2L1 Toolkit · 逻辑长记录";
    $("modeLink").href = "/studio.html?mode=logic";
    text("modeLink", "短帧采集 →");
    for (const id of ["run", "stop", "single", "auto", "shortHelp"]) $(id).hidden = true;
    $("storage").hidden = $("browse").hidden = false;
    $("trigger").closest("section").hidden = true;
    $("rate").closest("section").hidden = true;
    const channels = $("lanes").closest("section");
    channels.id = "channels";
    channels.querySelector(".row").append($("locate"));
    $("rateBank").append($("bank").closest("label"));
    $("beginLog").onclick = () => syncArchive("begin");
    $("endLog").onclick = () => syncArchive("end");
    $("listRefresh").onclick = () => syncArchive();
    $("older").onclick = () => syncArchive("older");
    $("loadPage").onclick = () => readWindow();
    $("backPage").onclick = () => readWindow(-1);
    $("nextPage").onclick = () => readWindow(1);
    $("cancelPage").onclick = () => loadingPage?.abort();
    $("seekTime").oninput = $("readCount").oninput = seekInfo;
    $("sessions").onchange = () => seekTo(0);
    $("seek").oninput = () => seekTo(num("seek"));
    for (const id of ["logHz", "logLength", "logUnit", "flush"]) $(id).oninput = planLog;
    text("emptyTitle", "等待回读");
    text("emptyHint", "选择记录后点击「读入波形」");
    setInterval(() => {
        if (!document.hidden && recording?.Running) syncArchive("poll");
    }, 1300);
}
