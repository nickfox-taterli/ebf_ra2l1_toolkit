"use strict";

// 视口始终使用采样序号(频域用谱线序号), 拖动和缩放不会改动板端采样参数.
function extent() {
    return spectrumMode ? frame.rows[0].Spectrum.MV.length - 1 : Math.max(1, frame.count - 1);
}
function setView(center, span) {
    if (!frame) return;
    span = Math.min(extent(), Math.max(2, span));
    viewport = { start: Math.max(0, Math.min(extent() - span, center - span / 2)), span };
    draw();
}
function zoom(factor, ratio) {
    if (!frame) return;
    const span = Math.min(extent(), Math.max(2, viewport.span * factor));
    setView(viewport.start + ratio * viewport.span + (0.5 - ratio) * span, span);
}
function valueAt(row, i) {
    if (spectrumMode) return row.Spectrum.MV[i];
    return digital
        ? Number(row.Bits[Math.min(i, row.Bits.length - 1)])
        : (row.Codes[i] * row.ReferenceMV) / 4096;
}
function plotArea() {
    const canvas = $("screen");
    const width = canvas.clientWidth,
        height = canvas.clientHeight;
    const left = digital ? 46 : width < 420 ? 45 : 62;
    return { width, height, left, top: 32, w: width - left - 16, h: height - 64 };
}
function draw() {
    const { width, height, left, top, w, h } = plotArea();
    if (w < 1 || h < 1) return;
    const canvas = $("screen"),
        ctx = canvas.getContext("2d"),
        ratio = devicePixelRatio;
    if (
        canvas.width !== Math.round(width * ratio) ||
        canvas.height !== Math.round(height * ratio)
    ) {
        canvas.width = Math.round(width * ratio);
        canvas.height = Math.round(height * ratio);
    }
    ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
    const dark = $("shade").checked;
    $("plot").classList.toggle("dark", dark);
    const ink = dark ? "#afc5db" : "#3b5771",
        minor = dark ? "#213449" : "#dfebf4",
        major = dark ? "#435c73" : "#b5c7d7";
    const colors = dark
        ? palette
        : ["#ac5605", "#006bb2", "#007c59", "#ba315c", "#7c41bb", "#c63513", "#387507", "#5a6982"];
    const mark = dark ? "#ffa297" : "#ae291e";
    ctx.fillStyle = dark ? "#0b1623" : "#fcfdff";
    ctx.fillRect(0, 0, width, height);
    ctx.font = "11px ui-monospace,monospace";
    ctx.textBaseline = "middle";
    function label(s, x, y, c = ink, align = "center") {
        ctx.textAlign = align;
        ctx.fillStyle = c;
        ctx.fillText(s, x, y);
    }
    function line(x, y, endX, endY, c) {
        ctx.strokeStyle = c;
        ctx.beginPath();
        ctx.moveTo(x, y);
        ctx.lineTo(endX, endY);
        ctx.stroke();
    }
    for (let i = 0; i <= 10; i++) {
        const x = left + (w * i) / 10;
        line(x, top, x, top + h, i % 5 ? minor : major);
    }
    const divisions = digital && frame ? frame.rows.length : 8;
    for (let i = 0; i <= divisions; i++) {
        const y = top + (h * i) / divisions;
        line(left, y, left + w, y, i % 4 ? minor : major);
    }
    if (!frame) return;
    const { rows, hz, trigger } = frame,
        { start, span } = viewport;
    const xAt = (i) => left + (w * (i - start)) / span;
    const unit = spectrumMode ? rows[0].Spectrum.StepHz : 1 / hz;
    const axis = spectrumMode ? frequency : duration;
    const position = (i) => axis((i - (spectrumMode ? 0 : (trigger ?? -frame.offset))) * unit);
    text("timebase", axis((span * unit) / 10) + " / 格");
    for (let i = 0; i <= 10; i += w < 450 ? 5 : 2) {
        label(
            position(start + (span * i) / 10),
            left + (w * i) / 10,
            top + h + 17,
            ink,
            i === 10 ? "right" : i ? "center" : "left",
        );
    }
    // 多路可以独立调垂直位置. 左侧刻度跟随首路, FFT 共用纵轴方便比较.
    const scales = rows.map((r) => config.find((c) => c.pin === r.Pin) || lane(r.Pin));
    let maxMV = 1;
    if (spectrumMode) {
        for (const f of [frame, reference])
            if (f) for (const r of f.rows) maxMV = Math.max(maxMV, ...r.Spectrum.MV);
        maxMV = Math.ceil(maxMV * 1.08);
    }
    function yAt(k, v) {
        if (digital) return top + (h * (k + 0.79 - 0.58 * v)) / divisions;
        if (spectrumMode) return top + h * (1 - v / maxMV);
        return top + h * (0.5 - (v - scales[k].center) / (8 * scales[k].scale));
    }
    if (digital) {
        // 顶部留给协议标记. 只画当前视口内的部分, 放大后再补上放得下的文字.
        for (const item of frame.decoded?.Symbols || []) {
            if (item.End < start || item.Start > start + span) continue;
            const x = Math.max(left, xAt(item.Start));
            const end = Math.min(left + w, xAt(item.End + 1));
            const size = Math.max(1, end - x - 1);
            const tint = item.Error ? mark : colors[1];
            ctx.fillStyle = tint;
            ctx.fillRect(x, 25, size, 2);
            if (size < 12) continue;
            ctx.globalAlpha = 0.12;
            ctx.fillRect(x, 5, size, 20);
            ctx.globalAlpha = 1;
            // 几个字节挤在一屏时, 键码和发送字节可以省掉前缀.
            const first = item.Text.split(" · ", 1)[0];
            const compact = first.replace(/^(PS\/2|TX|站号) /, "").split(" ", 1)[0];
            for (const title of [item.Text, first, compact]) {
                if (ctx.measureText(title).width + 6 > size) continue;
                label(title, x + size / 2, 15, tint);
                break;
            }
        }
        rows.forEach((r, k) =>
            label(r.Pin, left - 6, yAt(k, 0.5), colors[k % colors.length], "right"),
        );
    } else {
        for (let i = 0; i <= 8; i += 2) {
            const mv = spectrumMode
                ? (maxMV * (8 - i)) / 8
                : scales[0].center + (4 - i) * scales[0].scale;
            label(fmt(mv, "", 1), left - 7, top + (h * i) / 8, colors[0], "right");
        }
        label("mV", left - 7, 14, ink, "right");
        rows.forEach((r, k) => {
            const step = width < 540 ? 49 : 112;
            const name = r.Pin + (width < 540 || spectrumMode ? "" : " · " + scales[k].scale);
            label(name, left + k * step, 14, colors[k], "left");
        });
        if (reference) label("虚线参考", width - 12, 14, ink, "right");
    }
    ctx.save();
    ctx.beginPath();
    ctx.rect(left - 1, top - 1, w + 2, h + 2);
    ctx.clip();
    function trace(f, opacity, dash = false) {
        ctx.globalAlpha = opacity;
        ctx.setLineDash(dash ? [5, 4] : []);
        ctx.lineWidth = dash ? 1.2 : 1.65;
        f.rows.forEach((row, k) => {
            ctx.strokeStyle = colors[k % colors.length];
            ctx.beginPath();
            const first = Math.floor(start),
                last = Math.min(extent(), Math.ceil(start + span));
            let prev;
            for (let i = first; i <= last; i++) {
                const x = xAt(i),
                    y = yAt(k, valueAt(row, i));
                if (i === first) ctx.moveTo(x, y);
                else {
                    if (digital) ctx.lineTo(x, prev);
                    ctx.lineTo(x, y);
                }
                prev = y;
            }
            ctx.stroke();
        });
    }
    if (!spectrumMode) historyFrames.forEach((f, k) => trace(f, 0.25 - 0.03 * k));
    if (reference) trace(reference, 0.72, true);
    trace(frame, 1);
    if (!spectrumMode && Number.isInteger(trigger)) {
        ctx.lineWidth = 1;
        ctx.setLineDash([5, 5]);
        line(xAt(trigger), top, xAt(trigger), top + h, mark);
        const k = rows.findIndex((r) => r.Pin === frame.source);
        if (!digital && k !== -1) {
            const y = yAt(k, frame.threshold);
            line(left, y, left + w, y, mark);
        }
    }
    ctx.restore();
    if (!spectrumMode && trigger >= start && trigger <= start + span)
        label("▼T", xAt(trigger), top + 7, mark);
    const fields = $("cursorValues");
    fields.replaceChildren();
    if (!$("cursors").checked) return;
    // 读数吸附到实际采样点, 不在逻辑边沿和模拟点之间插值.
    const [a, b] = ["A", "B"].map((name, k) => {
        const i = frame.count === 1 ? 0 : Math.round(start + (span * num("cursor" + name)) / 1000);
        const x = xAt(Math.max(start, Math.min(i, start + span)));
        const c = k ? (dark ? "#b0bfff" : "#334baf") : dark ? "#ffc66d" : "#924b00";
        line(x, top, x, top + h, c);
        label(name, x + (k ? -8 : 8), top + h - 11, c);
        fields.append(make("span", name + " " + position(i)));
        return i;
    });
    const diff = Math.abs(b - a) * unit;
    fields.append(make("b", (spectrumMode ? "Δf " : "Δt ") + axis(diff)));
    if (!spectrumMode && diff) fields.append(make("b", "1/Δt " + frequency(1 / diff)));
    for (const row of rows) {
        const v = valueAt(row, a),
            u = valueAt(row, b);
        fields.append(
            make(
                "span",
                row.Pin +
                    " " +
                    (digital
                        ? v + " → " + u
                        : fmt(v) + " → " + fmt(u) + " mV · Δ " + fmt(u - v, " mV")),
            ),
        );
    }
}
function setupPlot() {
    const canvas = $("screen");
    new ResizeObserver(draw).observe(canvas);
    function point(e) {
        const { left, w } = plotArea();
        return Math.min(
            1,
            Math.max(0, (e.clientX - canvas.getBoundingClientRect().left - left) / w),
        );
    }
    canvas.addEventListener(
        "wheel",
        (e) => {
            if (!frame) return;
            e.preventDefault();
            zoom(e.deltaY < 0 ? 0.78 : 1 / 0.78, point(e));
        },
        { passive: false },
    );
    let drag;
    canvas.onpointerdown = (e) => {
        if (!frame || e.button !== 0) return;
        const x = point(e);
        const cursor =
            $("cursors").checked &&
            ["cursorA", "cursorB"].find((id) => Math.abs(num(id) / 1000 - x) * plotArea().w < 12);
        drag = { x, cursor, center: viewport.start + viewport.span / 2, id: e.pointerId };
        canvas.setPointerCapture(e.pointerId);
    };
    canvas.onpointermove = (e) => {
        if (!drag || drag.id !== e.pointerId) return;
        const x = point(e);
        if (drag.cursor) {
            $(drag.cursor).value = Math.round(1000 * x);
            draw();
        } else setView(drag.center + (drag.x - x) * viewport.span, viewport.span);
    };
    canvas.onlostpointercapture = () => {
        if (drag?.cursor) store();
        drag = null;
    };
}
