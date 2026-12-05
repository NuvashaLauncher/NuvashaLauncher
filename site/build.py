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
    "cli": "CLI - Nuvasha Launcher",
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


def render_man(path: Path) -> str:
    import html as html_mod
    lines = path.read_text(encoding="utf-8").splitlines()
    out = ['    <div class="prose">', '      <h1>Command-line interface</h1>']
    in_tp = False
    for raw in lines:
        if raw.startswith('.\\"') or raw.startswith('.TH '):
            continue
        if raw.startswith('.SH '):
            if in_tp:
                out.append('</p>')
                in_tp = False
            out.append(f'      <h2>{html_mod.escape(raw[4:].strip("\""))}</h2>')
        elif raw.startswith('.SS '):
            if in_tp:
                out.append('</p>')
                in_tp = False
            out.append(f'      <h3>{html_mod.escape(raw[4:].strip("\""))}</h3>')
        elif raw == '.TP':
            if in_tp:
                out.append('</p>')
            out.append('      <p><code>')
            in_tp = True
        elif raw == '.PP':
            if in_tp:
                out.append('</p>')
                in_tp = False
            out.append('      <p>')
        elif raw.startswith('.'):
            txt = re.sub(r'^\\.[A-Z]+\s*', '', raw).replace('\\-', '-').replace('\\&', '')
            txt = re.sub(r'\\f[BIRP]', '', txt).replace('"', '')
            if in_tp:
                out[-1] += html_mod.escape(txt) + '</code><br>'
                in_tp = False
            else:
                out.append(f'      <p>{html_mod.escape(txt)}</p>')
        else:
            txt = raw.replace('\\-', '-').replace('\\&', '')
            txt = re.sub(r'\\f[BIRP]', '', txt)
            out.append('      ' + html_mod.escape(txt))
    out.append('    </div>')
    return '\n'.join(out) + '\n'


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
        "cli": render_man(ROOT / "data/nuvashalauncher.1"),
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
