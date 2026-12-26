"use strict";
const guest = document.querySelector("#guest");
const canvas = guest.querySelector("canvas");
const notify = (loricaDemo, detail) => parent.postMessage({ loricaDemo, detail }, location.origin);
// Only the two images verified by build-pages.sh may be mounted. Keep the
// original 1.6.2 URL so returning visitors can reuse their cached image.
const version = new URLSearchParams(location.search).get("version");
const image = version === "1.6.2" ? "runtime/desktop.iso" : "runtime/desktop-2.0.0-alpha.1.iso";

function fitScreen() {
    if (!canvas.width || !canvas.height) return;
    const scale = Math.min(guest.clientWidth / canvas.width, guest.clientHeight / canvas.height);
    guest.style.setProperty("--screen-width", `${canvas.width * scale}px`);
    guest.style.setProperty("--screen-height", `${canvas.height * scale}px`);
}
new ResizeObserver(fitScreen).observe(guest);
// The emulator owns the backing pixels and changes them as the guest switches video modes.
new MutationObserver(fitScreen).observe(canvas, {attributeFilter: ["width", "height"]});
fitScreen();
const lib = document.createElement("script");
lib.src = "runtime/v86.js";
lib.onerror = () => notify("error");
lib.onload = () => {
    try {
        // Frozen API names in this specific upstream Closure-built v86_64 bundle.
        // Replace the bundle, option mapping and checksums together on upgrades.
        const vm = new V86({
            sk: "runtime/v86.wasm",
            Sb: { url: "runtime/seabios.bin" },
            Ue: { url: "runtime/vgabios.bin" },
            $a: { url: image },
            Ia: 512 * 1024 * 1024,
            La: 16 * 1024 * 1024,
            Ab: true,
            nc: 0x123,
            screen: { oc: guest, Nn: false },
            Yk: true,
        });
        let line = "";
        let shell = false, dock = false;
        vm.u.register("serial0-output-byte", byte => {
            if (byte === 10) {
                if (!shell || !dock) {
                    shell ||= line.includes("[SHELL] ready");
                    dock ||= line.includes("[DOCK] ready");
                    if (shell && dock) notify("ready");
                }
                line = "";
            } else if (line.length < 2048) line += String.fromCharCode(byte);
        });
        let lastPercent = -1;
        vm.u.register("download-progress", event => {
            if (event.gh !== image || !(event.total > 0)) return;
            const percent = Math.min(100, Math.floor(10 * event.loaded / event.total) * 10);
            if (percent > lastPercent) {
                lastPercent = percent;
                notify("progress", percent);
            }
        });
        vm.u.register("download-error", () => notify("error"));
        vm.u.register("emulator-loaded", () => { notify("booting"); vm.Pg(); });
        guest.addEventListener("click", () => {
            guest.focus();
            if (!document.pointerLockElement && guest.requestPointerLock) {
                try {
                    guest.requestPointerLock()?.catch(() => {});
                } catch { /* Keyboard input still works. */ }
            }
        });
    } catch { notify("error"); }
};
window.addEventListener("unhandledrejection", () => notify("error"));
// The emulator normally owns Tab. Give keyboard users a way back to the page.
window.addEventListener("keydown", event => {
    if (event.key === "Escape" && event.shiftKey) {
        event.preventDefault();
        event.stopImmediatePropagation();
        document.exitPointerLock?.();
        notify("release");
    }
}, true);
document.head.append(lib);
