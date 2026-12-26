// Material creates a search dialog and separate code toolbars at page load.
window.addEventListener("load", () => {
    const search = document.querySelector(".md-search[role=dialog]");
    if (search && !search.hasAttribute("aria-label")) {
        search.setAttribute("aria-label", "Search LoricaOS documentation");
    }
    document.querySelectorAll("nav.md-code__nav").forEach((nav, index) => {
        nav.setAttribute("aria-label", `Code example ${index + 1} actions`);
    });
});
