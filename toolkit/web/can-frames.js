"use strict";

const hasSlots = !!$("slot");

// 输入按字节检查. UTF-8 的中文字符通常占三个字节, 直接按字符数限制会漏掉超长帧.
function encodeData(type, data) {
    if (type === "text") {
        const bytes = new TextEncoder().encode(data);
        return Array.from(bytes, (b) => b.toString(16).padStart(2, "0"))
            .join("")
            .toUpperCase();
    }

    const compact = data.replace(/\s/g, "");
    if (type !== "hex" || !/^(?:[a-f0-9]{2})*$/i.test(compact)) {
        throw Error("请输入完整的 HEX 字节");
    }
    return compact.toUpperCase();
}

function maxBytes() {
    if (hasSlots || $("kind").value === "0") {
        return 8;
    }
    return Number($("length").value);
}

function currentData() {
    const raw = encodeData($("encoding").value, $("data").value);
    if (raw.length > maxBytes() * 2) {
        throw Error("超过当前帧的 " + maxBytes() + " 字节上限");
    }
    return raw;
}

function showByteCount() {
    const label = $("byteCount");
    $("data").placeholder =
        $("encoding").value === "text" ? "输入 UTF-8 字符串" : "输入 HEX，留空发送空帧";
    try {
        const size = encodeData($("encoding").value, $("data").value).length / 2;
        label.textContent = size + " / " + maxBytes() + " B";
        label.classList.toggle("error", size > maxBytes());
    } catch {
        label.textContent = "请检查 HEX";
        label.classList.add("error");
    }
}

function checkedInt(value, min, max) {
    if (!Number.isInteger(value) || value < min || value > max) {
        throw Error("数值应在 " + min + " 到 " + max + " 之间");
    }
    return value;
}

// ID 用固定宽度的十六进制字符串保存, 避免把 00000321 读成标准帧.
function canonicalID(input, extended) {
    if (typeof input !== "string" || !/^(?:0x)?[a-f0-9]{1,8}$/i.test(input)) {
        throw Error("请检查十六进制 ID");
    }
    const id = checkedInt(parseInt(input, 16), 0, extended ? 0x1fffffff : 0x7ff);
    return id
        .toString(16)
        .toUpperCase()
        .padStart(extended ? 8 : 3, "0");
}

function validateCan(entry) {
    const id = canonicalID(entry.id, entry.id?.length === 8);
    const type = entry.type;
    const preset = { name: entry.name, id, type };
    if (type === "rtr") {
        preset.dlc = checkedInt(entry.dlc, 0, 8);
    } else {
        if (typeof entry.data !== "string" || /[\r\n]/.test(entry.data)) {
            throw Error("请填写单行帧内容");
        }
        preset.data = entry.data;
        preset.hex = encodeData(type, entry.data);
        if (preset.hex.length > (hasSlots ? 16 : 128)) {
            throw Error("帧内容过长");
        }
    }

    if (!entry.task) {
        return preset;
    }

    // 任务只保存参数. 浏览器打开, 切换接口和导入文件都不能启动任务.
    const task = entry.task;
    preset.task = {
        mode: task.mode,
        slot: checkedInt(task.slot, 1, 6),
        count: checkedInt(task.count, 0, 0xffffffff),
    };
    if (task.mode === "every") {
        preset.task.period = checkedInt(task.period, 1, 86400000);
        preset.task.step = checkedInt(task.step, 0, id.length === 8 ? 0x1fffffff : 0x7ff);
    } else if (task.mode === "reply") {
        const trigger = task.trigger.trim().toUpperCase();
        const raw = trigger.replace(/#R$/, "");
        if (raw.length > 3 && raw.length !== 8) {
            throw Error("标准 ID 最多 3 位，扩展 ID 固定 8 位");
        }
        const remote = trigger.endsWith("#R");
        const key = canonicalID(raw, raw.length === 8);
        if (key === id && remote === (type === "rtr")) {
            throw Error("应答帧不能与触发帧相同");
        }
        preset.task.trigger = key + (remote ? "#R" : "");
    } else {
        throw Error("未知的任务类型");
    }
    return preset;
}

function captureCan(name) {
    const extended = $("format").value === (hasSlots ? "ext" : "1");
    const remote = $("type").value === (hasSlots ? "rtr" : "1");
    const entry = {
        name,
        id: canonicalID($("id").value.trim(), extended),
        type: remote ? "rtr" : $("encoding").value,
        data: $("data").value,
        dlc: $("dlc").valueAsNumber,
    };

    if (hasSlots && action !== "send") {
        entry.task = {
            mode: action,
            slot: value("slot"),
            count: value("count"),
        };
        if (action === "reply") {
            entry.task.trigger = $("trigger").value;
        } else {
            entry.task.period = value("period");
            entry.task.step = value("step", 16);
        }
    } else if (!hasSlots) {
        entry.task = {
            mode: "every",
            slot: 1,
            count: $("count").valueAsNumber,
            period: $("period").valueAsNumber,
            step: hex("step"),
        };
    }

    return entry;
}

function canWire(frame) {
    return frame.id + "#" + (frame.type === "rtr" ? "R" + frame.dlc : frame.hex);
}

// 板子只保留线上参数. 必须逐项相同才显示电脑里保存的名字, 避免槽被重用后串名.
function slotTemplate(job) {
    return savedFrames.find((frame) => {
        const task = frame.task;
        if (
            !task ||
            task.slot !== job.Slot ||
            task.count !== job.Count ||
            canWire(frame) !== job.Frame
        ) {
            return false;
        }
        if (task.mode === "reply") {
            return task.trigger === job.Trigger;
        }
        return !job.Trigger && task.period === job.Period && task.step === job.Step;
    });
}

function loadCan(frame) {
    const extended = frame.id.length === 8;
    const remote = frame.type === "rtr";
    $("id").value = frame.id;
    $("encoding").value = remote ? "hex" : frame.type;
    $("data").value = frame.data ?? "";
    $("dlc").value = frame.dlc ?? 8;

    const task = frame.task;
    $("count").value = task?.count ?? 1;
    $("period").value = task?.period ?? 250;
    $("step").value = (task?.step ?? 0).toString(16).toUpperCase();
    if (hasSlots) {
        $("format").value = extended ? "ext" : "std";
        $("type").value = remote ? "rtr" : "data";
        $("slot").value = task?.slot ?? 1;
        $("trigger").value = task?.trigger ?? "";
        frameType();
        setAction(task?.mode ?? "send");
        message("已载入「" + frame.name + "」，请核对后再发送或设置。");
    } else {
        $("format").value = Number(extended);
        $("type").value = Number(remote);
        format();
        if (task?.mode === "reply") {
            $("count").value = 1;
            msg("H7 仅载入应答帧内容，发送次数设为 1。");
        } else {
            msg("已载入「" + frame.name + "」。");
        }
    }
    showByteCount();
}

async function sendCanOnce(frame) {
    if (hasSlots) {
        await api("send", { Frame: canWire(frame) });
        message("已提交「" + frame.name + "」，请核对 TX 和对端记录。");
        return;
    }
    await send({
        id: parseInt(frame.id, 16),
        extended: frame.id.length === 8,
        remote: frame.type === "rtr",
        data: frame.hex ?? "",
        dlc: frame.dlc ?? 0,
        period: 250,
        count: 1,
        step: 0,
    });
}

function describeCan(frame) {
    const parts = [frame.id];
    if (frame.type === "rtr") {
        parts.push("RTR " + frame.dlc);
    } else {
        parts.push(frame.type === "text" ? "字符串 " + frame.data : "HEX " + frame.data);
    }
    const task = frame.task;
    if (task?.mode === "reply") {
        parts.unshift("应答 " + task.trigger);
    } else if (task) {
        parts.unshift(task.period + " ms × " + (task.count || "持续"));
    }
    return parts.join(" · ");
}

const frameAdapter = {
    key: "can.frames.v1",
    file: "CAN-frames.json",
    validate: validateCan,
    capture: captureCan,
    load: loadCan,
    describe: describeCan,
    send: sendCanOnce,
    refresh() {
        controls();
        if (hasSlots) {
            slots();
        }
    },
    legacy() {
        if (hasSlots) {
            return [];
        }
        const saved = JSON.parse(localStorage.getItem("h7can.frames") || "[]");
        return saved.map((item, index) =>
            validateCan({
                name: "快捷帧 " + (index + 1),
                id: canonicalID(item.id.toString(16), item.extended),
                type: item.remote ? "rtr" : "hex",
                data: item.data,
                dlc: item.dlc,
                task: {
                    mode: "every",
                    slot: 1,
                    count: item.count,
                    period: item.period,
                    step: item.step,
                },
            }),
        );
    },
};

$("data").addEventListener("input", showByteCount);
$("encoding").addEventListener("change", showByteCount);
$("kind")?.addEventListener("change", showByteCount);
$("length")?.addEventListener("change", showByteCount);
showByteCount();
