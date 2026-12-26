"use strict";
const viewport = document.querySelector("#viewport");
const idle = document.querySelector("#idle");
const state = document.querySelector("#state");
const boot = document.querySelector("#boot");
const stop = document.querySelector("#stop");
const expand = document.querySelector("#expand");
const panel = document.querySelector("#console");
const versions = document.querySelector("#versions");
const controls = document.querySelector(".controls");
const poster = document.querySelector("#poster");
const release = document.querySelector("#release");
const size = document.querySelector("#size");
let frame, deadline, loading = false;

const requested = new URLSearchParams(location.search).get("version");
const choices = [...versions.querySelectorAll("input")];
let selected = choices.find(input => input.value === requested) || choices.find(input => input.defaultChecked);
selected.checked = true;

function versionName() {
    return selected.labels[0].textContent.trim();
}

function updateVersion() {
    poster.src = `../assets/demo-${selected.value}.webp`;
    size.textContent = `About ${selected.dataset.size} MB · No installation`;
    release.href = `https://github.com/LoricaOS/LoricaOS/releases/tag/v${selected.value}`;
    release.textContent = `${versionName()} release notes`;
    document.querySelector("#download").href = release.href;
    state.textContent = "Ready to boot";
}

versions.addEventListener("change", event => {
    selected = event.target;
    updateVersion();
});
updateVersion();
boot.hidden = size.hidden = versions.hidden = false;

function reset(message) {
    clearTimeout(deadline);
    panel.classList.remove("running");
    frame?.remove();
    frame = null;
    loading = false;
    idle.hidden = versions.hidden = false;
    controls.hidden = true;
    state.textContent = message;
    if (document.fullscreenElement === panel) document.exitFullscreen();
    boot.focus({ preventScroll: true });
}
boot.addEventListener("click", () => {
    if (frame) return;
    if (typeof WebAssembly !== "object") {
        state.textContent = "This browser doesn’t support WebAssembly.";
        return;
    }
    loading = true;
    state.textContent = "Loading demo files…";
    frame = document.createElement("iframe");
    frame.className = "demo-frame";
    frame.title = `LoricaOS ${versionName()} live desktop`;
    frame.setAttribute("sandbox", "allow-scripts allow-same-origin allow-pointer-lock");
    frame.src = `vm.html?version=${encodeURIComponent(selected.value)}`;
    idle.hidden = versions.hidden = true;
    controls.hidden = false;
    expand.hidden = !document.fullscreenEnabled;
    viewport.append(frame);
    stop.focus({ preventScroll: true });
    panel.scrollIntoView({ block: "nearest" });
    deadline = setTimeout(() => reset("Boot timed out. Try again or download the ISO."), 120000);
});
stop.addEventListener("click", () => reset("Session stopped. You can start over."));
expand.addEventListener("click", async () => {
    try {
        if (document.fullscreenElement === panel) await document.exitFullscreen();
        else await panel.requestFullscreen();
    } catch {
        state.textContent = "Fullscreen isn’t available here.";
    }
});
document.addEventListener("fullscreenchange", () => {
    expand.textContent = document.fullscreenElement === panel ? "Exit fullscreen" : "Fullscreen";
});
window.addEventListener("message", event => {
    if (!frame || event.origin !== location.origin || event.source !== frame.contentWindow) return;
    switch (event.data?.loricaDemo) {
    case "progress": {
        const percent = event.data.detail;
        if (loading && Number.isInteger(percent) && percent >= 0 && percent <= 100) {
            state.textContent = `Downloading desktop image… ${percent}%`;
        }
        break;
    }
    case "booting": loading = false; state.textContent = "Booting LoricaOS…"; break;
    case "ready":
        loading = false;
        clearTimeout(deadline);
        panel.classList.add("running");
        state.textContent = `Desktop ready · ${versionName()}`;
        break;
    case "release": stop.focus(); break;
    case "error": reset("Couldn’t load the demo. Try again or download the ISO."); break;
    }
});
