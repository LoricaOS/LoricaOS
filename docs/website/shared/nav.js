"use strict";

const toggle = document.querySelector(".menu");
const navigation = document.getElementById(toggle.getAttribute("aria-controls"));
const closeMenu = () => toggle.setAttribute("aria-expanded", "false");

toggle.hidden = false;
toggle.addEventListener("click", () => {
    toggle.setAttribute("aria-expanded", String(toggle.getAttribute("aria-expanded") !== "true"));
});
document.addEventListener("keydown", event => {
    if (event.key === "Escape" && toggle.getAttribute("aria-expanded") === "true") {
        closeMenu();
        toggle.focus();
    }
});
document.addEventListener("click", event => {
    if (!toggle.contains(event.target)) closeMenu();
});
document.addEventListener("focusin", event => {
    if (event.target !== toggle && !navigation.contains(event.target)) closeMenu();
});
