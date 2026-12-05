#!/usr/bin/env python3
"""Build the Nuvasha Launcher website into _site/.

Usage: python3 site/build.py [output-dir]

Requires the `markdown` package (pip install markdown).
"""
import re
import shutil
import sys
from pathlib import Path

import markdown

ROOT = Path(__file__).resolve().parent.parent
SITE = ROOT / "site"
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "_site"

PAGES = {
    "index": "Nuvasha Launcher - Minecraft launcher for Linux",
    "install": "Install - Nuvasha Launcher",
    "docs": "Documentation - Nuvasha Launcher",
    "changelog": "Changelog - Nuvasha Launcher",
}


def render_md(path: Path) -> str:
    text = path.read_text(encoding="utf-8")
    html = markdown.markdown(text, extensions=["fenced_code", "tables", "toc", "sane_lists"])
    # Convert fenced mermaid blocks into <div class="mermaid"> for client-side rendering.
    html = re.sub(
        r'<pre><code class="language-mermaid">(.*?)</code></pre>',
        r'<div class="mermaid">\1</div>',
        html,
        flags=re.DOTALL,
    )
    # Links to other repository files: point to GitHub.
    html = re.sub(
        r'href="(?!https?:|#|mailto:)([^"]+)"',
        lambda m: 'href="https://github.com/NuvashaLauncher/NuvashaLauncher/blob/main/%s"' % m.group(1).lstrip("./"),
        html,
    )
    return '    <div class="prose">\n%s\n    </div>\n' % html


def main() -> None:
    version = (ROOT / "VERSION").read_text().strip()
    template = (SITE / "template.html").read_text(encoding="utf-8")

    if OUT.exists():
        shutil.rmtree(OUT)
    (OUT / "assets").mkdir(parents=True)

    shutil.copy(SITE / "style.css", OUT / "style.css")
    shutil.copy(SITE / "site.js", OUT / "site.js")
    shutil.copy(
        ROOT / "data/icons/scalable/apps/com.github.NuvashaLauncher.NuvashaLauncher.svg",
        OUT / "assets/icon.svg",
    )
    shutil.copytree(ROOT / "docs/screenshots", OUT / "assets/screenshots")
    (OUT / ".nojekyll").write_text("")

    contents = {
        "index": (SITE / "pages/index.html").read_text(encoding="utf-8"),
        "install": (SITE / "pages/install.html").read_text(encoding="utf-8"),
        "docs": render_md(ROOT / "docs/architecture.md"),
        "changelog": render_md(ROOT / "CHANGELOG.md"),
    }

    for name, title in PAGES.items():
        page = template.replace("{{TITLE}}", title).replace("{{CONTENT}}", contents[name])
        for other in PAGES:
            page = page.replace("{{ACTIVE_%s}}" % other, ' class="active"' if other == name else "")
        page = page.replace("{{VERSION}}", version)
        (OUT / ("%s.html" % name)).write_text(page, encoding="utf-8")

    print("Built %d pages into %s" % (len(PAGES), OUT))


if __name__ == "__main__":
    main()
