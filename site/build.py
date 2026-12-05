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

NAV_ITEMS = ("index", "docs", "changelog")

DOC_GROUPS = [
    (
        "User documentation",
        [
            (
                "docs-overview",
                "Overview & installation",
                "Features, requirements and the install commands for every supported distribution.",
            ),
            (
                "docs-cli",
                "Command-line interface",
                "Launch instances, manage accounts and worlds, install loaders or Java, and import modpacks.",
            ),
        ],
    ),
    (
        "Developer documentation",
        [
            (
                "docs-architecture",
                "Architecture",
                "Repository layout, module boundaries, async ownership, persistence and security invariants.",
            ),
            (
                "docs-contributing",
                "Contributing",
                "Build the launcher, run the checks, cut a release and update translations.",
            ),
            (
                "docs-security",
                "Security policy",
                "Supported versions and how to report a vulnerability privately.",
            ),
            (
                "docs-packaging",
                "Packaging",
                "Flatpak, Debian, RPM and Arch packaging guides.",
            ),
            (
                "docs-conduct",
                "Code of conduct",
                "What the project expects from contributors and how to report unacceptable behaviour.",
            ),
        ],
    ),
]

DOC_SOURCES = {
    "docs-overview": ROOT / "README.md",
    "docs-architecture": ROOT / "docs/architecture.md",
    "docs-contributing": ROOT / "CONTRIBUTING.md",
    "docs-security": ROOT / "SECURITY.md",
    "docs-conduct": ROOT / "CODE_OF_CONDUCT.md",
}

PAGES = {
    "index": ("Nuvasha Launcher - Minecraft launcher for Linux", "index"),
    "docs": ("Documentation - Nuvasha Launcher", "docs"),
    "changelog": ("Changelog - Nuvasha Launcher", "changelog"),
}
for _group, _items in DOC_GROUPS:
    for _name, _title, _description in _items:
        PAGES[_name] = ("%s - Nuvasha Launcher" % _title, "docs")


def render_markdown(path: Path) -> str:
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
    return html


def prose(body: str) -> str:
    return '    <div class="prose">\n%s\n    </div>\n' % body


def render_md(path: Path) -> str:
    return prose(render_markdown(path))


def man_text(text: str) -> str:
    text = text.replace('\\ ', ' ')
    text = text.replace('\\-', '-').replace('\\&', '')
    text = re.sub(r'\\f[\[(]?[BIRP][\])]?', '', text)
    return text.replace('\\e', '\\').replace('\\~', ' ')


def man_args(text: str) -> list[str]:
    """Split roff arguments on spaces, honouring quotes and escaped spaces."""
    tokens: list[str] = []
    current: list[str] = []
    quoted = False
    for ch in text:
        if ch == '"':
            quoted = not quoted
        elif ch == ' ' and not quoted and not (current and current[-1] == '\\'):
            if current:
                tokens.append(''.join(current))
                current = []
        else:
            current.append(ch)
    if current:
        tokens.append(''.join(current))
    return tokens


def man_inline(macro: str, rest: str) -> str:
    alternating = {
        "BR": ("strong", None),
        "BI": ("strong", "em"),
        "RI": (None, "em"),
        "IR": ("em", None),
        "RB": (None, "strong"),
        "IB": ("em", "strong"),
    }
    args = man_args(rest)
    if macro == "B":
        styles = ["strong"] * len(args)
    elif macro == "I":
        styles = ["em"] * len(args)
    elif macro in alternating:
        styles = [alternating[macro][i % 2] for i in range(len(args))]
    else:
        styles = [None] * len(args)
    parts: list[str] = []
    last = ""
    for arg, style in zip(args, styles):
        plain = man_text(arg).strip()
        if not plain:
            continue
        text = html_mod.escape(plain)
        if style == "strong":
            text = "<strong>%s</strong>" % text
        elif style == "em":
            text = "<em>%s</em>" % text
        if parts and not (plain[0] in ",.:=" or last.endswith("=")):
            parts.append(" ")
        parts.append(text)
        last = plain
    return "".join(parts)


def render_man(path: Path) -> str:
    lines = path.read_text(encoding="utf-8").splitlines()
    out = ['<h1>Command-line interface</h1>']
    paragraph: list[str] = []
    preformatted: list[str] | None = None
    in_tp = False

    def flush() -> None:
        nonlocal paragraph
        if paragraph:
            out.append('<p>%s</p>' % ' '.join(paragraph))
            paragraph = []

    for raw in lines:
        if raw.startswith('.\\"') or raw.startswith('.TH '):
            continue
        if preformatted is not None:
            if raw == '.fi':
                out.append('<pre><code>%s</code></pre>' % html_mod.escape('\n'.join(preformatted)))
                preformatted = None
            else:
                preformatted.append(man_text(raw))
            continue
        if raw == '.nf':
            flush()
            preformatted = []
        elif raw in ('.fi', '.RS', '.RE'):
            flush()
        elif raw.startswith('.SH '):
            flush()
            out.append('<h2>%s</h2>' % html_mod.escape(raw[4:].strip('"')))
        elif raw.startswith('.SS '):
            flush()
            out.append('<h3>%s</h3>' % html_mod.escape(raw[4:].strip('"')))
        elif raw == '.PP':
            flush()
        elif raw == '.TP':
            flush()
            in_tp = True
        elif raw.startswith('.'):
            match = re.match(r'^\.([A-Za-z]+)\s*(.*)$', raw)
            inline = man_inline(match.group(1), match.group(2)) if match else html_mod.escape(raw)
            if in_tp:
                out.append('<p><code>%s</code></p>' % inline)
                in_tp = False
            else:
                paragraph.append(inline)
        else:
            text = html_mod.escape(man_text(raw))
            if in_tp:
                out.append('<p><code>%s</code></p>' % text)
                in_tp = False
            else:
                paragraph.append(text)
    flush()
    return '\n'.join(out) + '\n'


def render_packaging() -> str:
    return '\n'.join(
        render_markdown(ROOT / "packaging" / name / "README.md")
        for name in ("flatpak", "debian", "rpm", "arch")
    )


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


def docs_nav(active: str) -> str:
    out = ['      <aside class="docs-nav" aria-label="Documentation">']
    for group, items in DOC_GROUPS:
        out.append('        <div class="docs-group">')
        out.append('          <div class="docs-group-title">%s</div>' % group)
        out.append('          <ul>')
        for name, title, _description in items:
            current = ' class="active"' if name == active else ''
            out.append('            <li><a href="%s.html"%s>%s</a></li>' % (name, current, title))
        out.append('          </ul>')
        out.append('        </div>')
    out.extend(
        [
            '        <div class="docs-group">',
            '          <div class="docs-group-title">Project</div>',
            '          <ul>',
            '            <li><a href="changelog.html">Changelog</a></li>',
            '            <li><a href="%s/releases">Releases</a></li>' % REPO_URL,
            '            <li><a href="%s/issues">Issue tracker</a></li>' % REPO_URL,
            '          </ul>',
            '        </div>',
            '      </aside>',
        ]
    )
    return '\n'.join(out)


def docs_layout(active: str, body: str) -> str:
    return (
        '    <div class="docs-layout">\n'
        '%s\n'
        '      <article class="docs-body prose">\n'
        '%s\n'
        '      </article>\n'
        '    </div>\n' % (docs_nav(active), body)
    )


def render_docs_hub() -> str:
    out = [
        '    <section class="docs-hub">',
        '      <h1>Documentation</h1>',
        '      <p class="docs-intro">Practical instructions for using Nuvasha Launcher, plus the technical documentation behind it.</p>',
    ]
    for group, items in DOC_GROUPS:
        out.append('      <section class="docs-section">')
        out.append('        <h2>%s</h2>' % group)
        out.append('        <div class="docs-cards">')
        for name, title, description in items:
            out.append(
                '          <a class="docs-card" href="%s.html"><h3>%s</h3><p>%s</p></a>'
                % (name, title, description)
            )
        out.append('        </div>')
        out.append('      </section>')
    out.append('    </section>')
    return '\n'.join(out) + '\n'


def page_contents() -> dict[str, str]:
    contents = {
        "index": (SITE / "pages/index.html").read_text(encoding="utf-8"),
        "docs": render_docs_hub(),
        "docs-cli": docs_layout("docs-cli", render_man(ROOT / "data/nuvashalauncher.1")),
        "docs-packaging": docs_layout("docs-packaging", render_packaging()),
        "changelog": render_md(ROOT / "CHANGELOG.md"),
    }
    for name, path in DOC_SOURCES.items():
        contents[name] = docs_layout(name, render_markdown(path))
    return contents


def main() -> None:
    version = (ROOT / "VERSION").read_text().strip()
    template = (SITE / "template.html").read_text(encoding="utf-8")
    commands = install_commands()
    contents = page_contents()

    if OUT.exists():
        shutil.rmtree(OUT)
    (OUT / "assets").mkdir(parents=True)

    shutil.copy(ASSETS / "style.css", OUT / "style.css")
    shutil.copy(ASSETS / "site.js", OUT / "site.js")
    for hero in ("hero-light.webp", "hero-dark.webp"):
        shutil.copy(ASSETS / hero, OUT / "assets" / hero)
    shutil.copy(
        ROOT / "data/icons/scalable/apps/com.github.NuvashaLauncher.NuvashaLauncher.svg",
        OUT / "assets/icon.svg",
    )
    shutil.copytree(ROOT / "docs/screenshots", OUT / "assets/screenshots")
    (OUT / ".nojekyll").write_text("")

    for name, (title, nav_key) in PAGES.items():
        page = template.replace("{{TITLE}}", title).replace("{{CONTENT}}", contents[name])
        for nav in NAV_ITEMS:
            page = page.replace("{{ACTIVE_%s}}" % nav, ' class="active"' if nav == nav_key else "")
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
