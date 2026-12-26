"use strict";

// Without scripting, every screenshot is a direct link to the full image.
const screenLink = document.querySelector(".screen");
const caption = document.querySelector("figcaption");
const picker = document.querySelector(".picker");
picker.addEventListener("click", event => {
    const choice = event.target.closest("a");
    if (!choice || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    picker.querySelector("[aria-current]").removeAttribute("aria-current");
    choice.setAttribute("aria-current", "true");
    const image = screenLink.querySelector("img");
    image.alt = choice.dataset.alt;
    image.src = screenLink.href = choice.href;
    caption.textContent = choice.dataset.caption;
});

const viewer = document.querySelector("dialog");
if (viewer.showModal) {
    document.querySelectorAll("[data-enlarge]").forEach(link => {
        link.addEventListener("click", event => {
            if (event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
            event.preventDefault();
            const current = link === screenLink ? picker.querySelector("[aria-current]") : link;
            viewer.querySelector("#image-title").textContent = `v2 development preview · ${current.textContent.trim()}`;
            const image = viewer.querySelector("img");
            image.src = link.href;
            image.alt = link.querySelector("img").alt;
            viewer.showModal();
        });
    });
    viewer.querySelector("button").addEventListener("click", () => viewer.close());
    viewer.addEventListener("click", event => {
        if (event.target === viewer) viewer.close();
    });
}

// Copy only the visible command, never output, prompts or a different profile.
for (const block of document.querySelectorAll("details pre")) {
    const row = document.createElement("div");
    row.className = "snippet";
    block.replaceWith(row);
    const copy = document.createElement("button");
    copy.textContent = "Copy";
    copy.setAttribute("aria-live", "polite");
    let timer;
    copy.addEventListener("click", async () => {
        clearTimeout(timer);
        try {
            await navigator.clipboard.writeText(block.textContent);
            copy.textContent = "Copied";
        } catch {
            window.getSelection().selectAllChildren(block);
            copy.textContent = "Selected";
        }
        timer = setTimeout(() => { copy.textContent = "Copy"; }, 2500);
    });
    row.append(block, copy);
}
