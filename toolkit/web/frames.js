"use strict";

// 两种总线使用各自的编辑器, 共用命名, 存取和文件交换.
// 名称只在电脑端显示, 始终随帧内容一起保存.
const storageKey = frameAdapter.key;
let savedFrames = [];
let editing = null;

function parseFrames(source) {
    const list = JSON.parse(source);
    if (!Array.isArray(list)) {
        throw Error("帧库应为 JSON 数组");
    }

    return list.map((entry, index) => {
        const name = entry?.name;
        if (typeof name !== "string" || !name.trim() || name.trim().length > 48) {
            throw Error("请检查第 " + (index + 1) + " 条名称");
        }
        try {
            return frameAdapter.validate({ ...entry, name: name.trim() });
        } catch (e) {
            throw Error("第 " + (index + 1) + " 条，" + e.message);
        }
    });
}

function notifyFrame(message, error = false) {
    $("frameNote").textContent = message;
    $("frameNote").classList.toggle("error", error);
}

function editFrame(frame) {
    editing = frame;
    if (frame) {
        notifyFrame("正在编辑「" + frame.name + "」，修改后点更新，或取消编辑再另存。");
    } else {
        notifyFrame("填写名称保存当前帧。点击名称载入编辑。");
    }
    $("frameName").value = frame?.name || "";
    $("saveFrame").textContent = frame ? "更新" : "保存当前帧";
    $("cancelEdit").hidden = !frame;
}

function frameButton(label, action) {
    const button = document.createElement("button");
    button.textContent = label;
    button.onclick = action;
    return button;
}

function renderFrames() {
    $("frameTotal").textContent = savedFrames.length;
    $("exportFrames").disabled = !savedFrames.length;
    const list = $("frameList");
    list.replaceChildren();

    for (const frame of savedFrames) {
        const row = document.createElement("div");
        row.className = "frameRow";

        const load = frameButton("", () => {
            editFrame(frame);
            frameAdapter.load(frame);
        });
        load.title = frame.name + " · " + frameAdapter.describe(frame);
        const name = document.createElement("strong");
        name.textContent = frame.name;
        const data = document.createElement("code");
        data.textContent = frameAdapter.describe(frame);
        load.append(name, data);

        const send = frameButton("发送", () => act(() => frameAdapter.send(frame)));
        send.title = "只发一次";
        send.className = "sendFrame";
        const remove = frameButton("删除", () => {
            if (confirm("删除快捷帧「" + frame.name + "」？")) {
                commitFrames(
                    savedFrames.filter((item) => item !== frame),
                    "已删除快捷帧。",
                );
            }
        });

        row.append(load, send, remove);
        list.append(row);
    }
    frameAdapter.refresh();
}

function commitFrames(list, message) {
    try {
        localStorage.setItem(storageKey, JSON.stringify(list));
    } catch {
        notifyFrame("无法写入浏览器存储，请检查权限和剩余空间。", true);
        return;
    }

    savedFrames = list;
    editFrame(null);
    renderFrames();
    notifyFrame(message);
}

$("saveFrame").onclick = () => {
    try {
        const name = $("frameName").value.trim();
        if (!name) {
            throw Error("请为当前帧填写名称。");
        }

        const entry = frameAdapter.validate(frameAdapter.capture(name));
        const list = editing
            ? savedFrames.map((frame) => (frame === editing ? entry : frame))
            : [...savedFrames, entry];

        commitFrames(list, "已保存到本浏览器。点击名称可载入编辑。");
    } catch (e) {
        notifyFrame(e.message, true);
    }
};

$("cancelEdit").onclick = () => {
    editFrame(null);
    notifyFrame("已退出编辑，可将发送区的内容另存为新帧。");
};

$("exportFrames").onclick = () => {
    const file = new Blob([JSON.stringify(savedFrames, null, 2)], { type: "application/json" });
    const link = document.createElement("a");
    link.href = URL.createObjectURL(file);
    link.download = frameAdapter.file;
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1500);
};

$("importFrames").onclick = () => $("frameFile").click();

$("frameFile").onchange = async () => {
    const file = $("frameFile").files[0];
    $("frameFile").value = "";
    if (!file) {
        return;
    }

    // 整个文件通过检查才合并, 避免半份导入. 同名不同内容的帧都保留.
    try {
        const parsed = parseFrames(await file.text());
        const list = [...savedFrames];
        const known = new Set(list.map((frame) => JSON.stringify(frame)));
        for (const frame of parsed) {
            const key = JSON.stringify(frame);
            if (!known.has(key)) {
                list.push(frame);
                known.add(key);
            }
        }
        commitFrames(
            list,
            "已新增 " + (list.length - savedFrames.length) + " 条，重复帧已跳过。",
        );
    } catch (e) {
        notifyFrame("导入失败，" + e.message, true);
    }
};

try {
    const existing = localStorage.getItem(storageKey);
    if (existing) {
        savedFrames = parseFrames(existing);
    } else if (frameAdapter.legacy) {
        savedFrames = frameAdapter.legacy();
    }
} catch {
    notifyFrame("本地帧库读取失败，请检查浏览器存储。", true);
}
renderFrames();
