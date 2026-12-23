"use strict";

// 页面第一次绘制前就应用主题. 工作区里的子窗口同步变化, 不重启采集.
(() => {
    const media = matchMedia("(prefers-color-scheme: light)");
    function apply() {
        const key = localStorage.getItem("ra-theme") || "system";
        document.documentElement.dataset.theme =
            key === "system" ? (media.matches ? "light" : "dark") : key;
        const choice = document.getElementById("theme");
        if (choice) choice.value = key;
        window.dispatchEvent(new Event("themechange"));
    }
    if (window.parent !== window) document.documentElement.classList.add("embedded");
    media.addEventListener("change", apply);
    window.addEventListener("storage", (e) => {
        if (e.key === "ra-theme") apply();
    });
    document.addEventListener("DOMContentLoaded", () => {
        const choice = document.createElement("select");
        choice.id = "theme";
        choice.setAttribute("aria-label", "界面主题");
        for (const [key, label] of [
            ["system", "跟随系统"],
            ["light", "日间"],
            ["dark", "夜间"],
        ])
            choice.add(new Option(label, key));
        choice.onchange = () => {
            localStorage.setItem("ra-theme", choice.value);
            apply();
        };
        document.getElementById("transport").before(choice);
        apply();
    });
    apply();
})();
