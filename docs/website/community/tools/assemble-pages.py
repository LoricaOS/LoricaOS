"""Keep each Pages document and its small first-party styles and scripts together.

The CDN has served empty CSS and JS with HTTP 200. Inline at build time so
markup can't load without its styles. Leave the VM runtime lazy and separate.
"""
from pathlib import Path


def source(path, tag):
    text = path.read_text(encoding="utf-8")
    if not text.strip() or f"</{tag}" in text.lower():
        raise ValueError(f"Cannot inline {path}")
    return text


def assemble(page, styles, scripts):
    path = Path(page)
    html = path.read_text(encoding="utf-8")

    def replace_once(marker, replacement):
        nonlocal html
        if html.count(marker) != 1:
            raise ValueError(f"{page}: expected one {marker}")
        html = html.replace(marker, replacement)

    for name in styles:
        css = source(path.parent / name, "style")
        # Inlined URLs resolve against the document, not the shared stylesheet.
        if name == "../style.css":
            css = css.replace('url("assets/', 'url("../assets/')
        replace_once(f'<link rel="stylesheet" href="{name}">', f"<style>\n{css}</style>")

    # Inline scripts don't honor defer. Keep their order after the page markup.
    blocks = []
    for name in scripts:
        js = source(path.parent / name, "script")
        replace_once(f'<script defer src="{name}"></script>', "")
        blocks.append(f"<script>\n{js}</script>")
    replace_once("</body>", "\n".join([*blocks, "</body>"]))
    (Path("_site") / path).write_text(html, encoding="utf-8")


assemble("index.html", ["style.css", "community.css"], ["nav.js", "community.js"])
assemble("try/index.html", ["../style.css", "try.css"], ["try.js"])
assemble("try/vm.html", [], ["vm.js"])
