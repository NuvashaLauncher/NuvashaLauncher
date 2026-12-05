#!/usr/bin/env python3
"""Build the Nuvasha Launcher website into _site/.

Usage: python3 site/build.py [output-dir]

Requires the `markdown` package (pip install markdown).

This builds the website only. The Pages workflows merge the signed package
repositories from the pages-packages branch before deploying.
"""
import html as html_mod
import re
import shutil
import sys
from pathlib import Path

import markdown

ROOT = Path(__file__).resolve().parent.parent
SITE = ROOT / "site"
ASSETS = SITE / "assets"
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "_site"

REPO_URL = "https://github.com/NuvashaLauncher/NuvashaLauncher"
RAW_URL = "https://raw.githubusercontent.com/NuvashaLauncher/NuvashaLauncher/main"

PAGES = {
    "index": "Nuvasha Launcher - Minecraft launcher for Linux",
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
        lambda m: 'href="%s/blob/main/%s"' % (REPO_URL, m.group(1).lstrip("./")),
        html,
    )
    html = re.sub(
        r'src="(?!https?:|data:)([^"]+)"',
        lambda m: 'src="%s/%s"' % (RAW_URL, m.group(1).lstrip("./")),
        html,
    )
    return '    <div class="prose">\n%s\n    </div>\n' % html


def render_man(path: Path) -> str:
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


def install_commands() -> dict[str, str]:
    """Read the installation commands from README.md so the site cannot drift."""
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    try:
        section = readme.split("## Installation", 1)[1].split("## Documentation", 1)[0]
    except IndexError:
        raise SystemExit("README.md has no Installation section")
    blocks = re.findall(r"^### ([^\n]+)\n\n```sh\n(.*?)```", section, re.MULTILINE | re.DOTALL)
    commands = {name.strip().lower(): code.rstrip("\n") for name, code in blocks}
    if not commands:
        raise SystemExit("README.md has no installation code blocks")
    return commands


def main() -> None:
    version = (ROOT / "VERSION").read_text().strip()
    template = (SITE / "template.html").read_text(encoding="utf-8")
    commands = install_commands()

    if OUT.exists():
        shutil.rmtree(OUT)
    (OUT / "assets").mkdir(parents=True)

    shutil.copy(ASSETS / "style.css", OUT / "style.css")
    shutil.copy(ASSETS / "site.js", OUT / "site.js")
    shutil.copy(
        ROOT / "data/icons/scalable/apps/com.github.NuvashaLauncher.NuvashaLauncher.svg",
        OUT / "assets/icon.svg",
    )
    shutil.copytree(ROOT / "docs/screenshots", OUT / "assets/screenshots")
    (OUT / ".nojekyll").write_text("")

    contents = {
        "index": (SITE / "pages/index.html").read_text(encoding="utf-8"),
        "docs": render_md(ROOT / "docs/architecture.md"),
        "changelog": render_md(ROOT / "CHANGELOG.md"),
    }

    for name, title in PAGES.items():
        page = template.replace("{{TITLE}}", title).replace("{{CONTENT}}", contents[name])
        for other in PAGES:
            page = page.replace("{{ACTIVE_%s}}" % other, ' class="active"' if other == name else "")
        for key, code in commands.items():
            page = page.replace("{{INSTALL_%s}}" % key.upper(), html_mod.escape(code))
        page = page.replace("{{VERSION}}", version)
        leftover = sorted(set(re.findall(r"\{\{[A-Za-z0-9_]+\}\}", page)))
        if leftover:
            raise SystemExit(
                "Unreplaced placeholders in %s.html: %s" % (name, ", ".join(leftover))
            )
        (OUT / ("%s.html" % name)).write_text(page, encoding="utf-8")

    print("Built %d pages into %s" % (len(PAGES), OUT))


if __name__ == "__main__":
    main()
