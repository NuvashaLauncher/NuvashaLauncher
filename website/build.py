#!/usr/bin/env python3
"""Build the Nuvasha Launcher website into website/build/.

Usage: python3 website/build.py [output-dir]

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
WEBSITE = ROOT / "website"
ASSETS = WEBSITE / "assets"
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else WEBSITE / "build"

REPO_URL = "https://github.com/NuvashaLauncher/NuvashaLauncher"
RAW_URL = "https://raw.githubusercontent.com/NuvashaLauncher/NuvashaLauncher/main"

# Repository documents that are also rendered as pages on this website.
DOC_LINKS = {
    "README.md": "docs-overview.html",
    "CONTRIBUTING.md": "docs-contributing.html",
    "SECURITY.md": "docs-security.html",
    "CODE_OF_CONDUCT.md": "docs-conduct.html",
    "docs/architecture.md": "docs-architecture.html",
    "docs/troubleshooting.md": "docs-troubleshooting.html",
    "packaging/flatpak/README.md": "docs-packaging.html",
    "packaging/debian/README.md": "docs-packaging.html",
    "packaging/rpm/README.md": "docs-packaging.html",
    "packaging/arch/README.md": "docs-packaging.html",
}

NAV_ITEMS = ("index", "docs", "changelog")

DOC_GROUPS = [
    (
        "User documentation",
        [
            (
                "docs-overview",
                "Overview & installation",
                "Learn about Nuvasha, its features, system requirements and installation.",
            ),
            (
                "docs-cli",
                "Command-line interface",
                "Command-line usage, available options, examples and exit codes.",
            ),
            (
                "docs-troubleshooting",
                "Troubleshooting",
                "Diagnose real launcher errors, find logs, and recover from sign-in, download, Java, instance, modpack and launch failures.",
            ),
        ],
    ),
    (
        "Developer documentation",
        [
            (
                "docs-architecture",
                "Architecture",
                "Explore the internal architecture, modules and application design.",
            ),
            (
                "docs-contributing",
                "Contributing",
                "Set up a development environment and learn how to contribute.",
            ),
            (
                "docs-security",
                "Security policy",
                "Report security vulnerabilities and review supported versions.",
            ),
            (
                "docs-packaging",
                "Packaging",
                "Build and package Nuvasha for supported Linux distributions.",
            ),
            (
                "docs-conduct",
                "Code of conduct",
                "Community standards and contribution guidelines.",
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
    "docs-troubleshooting": ROOT / "docs/troubleshooting.md",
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
    # Links to other repository files: use the local page when the document is
    # rendered here, otherwise point to GitHub.
    def rewrite_href(match: re.Match) -> str:
        target = match.group(1)
        path, sep, anchor = target.partition("#")
        page = DOC_LINKS.get(path.lstrip("./"))
        if page is not None:
            return 'href="%s%s"' % (page, sep + anchor)
        return 'href="%s/blob/main/%s"' % (REPO_URL, target.lstrip("./"))

    html = re.sub(r'href="(?!https?:|#|mailto:)([^"]+)"', rewrite_href, html)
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


def add_heading_ids(body: str) -> str:
    """Give every h2/h3 an id, keeping existing ids and de-duplicating slugs."""
    seen: dict[str, int] = {}

    def replace(match: re.Match) -> str:
        level, attrs, text = match.group(1), match.group(2), match.group(3)
        if 'id="' in attrs:
            return match.group(0)
        slug = re.sub(r'[^a-z0-9]+', '-', re.sub(r'<[^>]+>', '', text).lower()).strip('-')
        slug = slug or 'section'
        seen[slug] = seen.get(slug, 0) + 1
        if seen[slug] > 1:
            slug = '%s-%d' % (slug, seen[slug])
        return '<h%s id="%s"%s>%s</h%s>' % (level, slug, attrs, text, level)

    return re.sub(r'<h([23])([^>]*)>(.*?)</h\1>', replace, body, flags=re.DOTALL)


def add_toc(body: str) -> str:
    """Insert an on-this-page bar after the title when a page has enough h2s."""
    body = add_heading_ids(body)
    headings = re.findall(r'<h2 id="([^"]+)">(.*?)</h2>', body, flags=re.DOTALL)
    if len(headings) < 3:
        return body
    links = '\n'.join(
        '        <a href="#%s">%s</a>' % (heading_id, re.sub(r'<[^>]+>', '', text).strip())
        for heading_id, text in headings
    )
    toc = '      <nav class="toc-bar" aria-label="On this page">\n%s\n      </nav>\n' % links
    match = re.search(r'</h1>', body)
    if match is None:
        return toc + body
    return body[:match.end()] + '\n' + toc + body[match.end():]


def demote_headings(html: str, prefix: str) -> str:
    """Shift headings down one level and namespace their ids."""
    def replace(match: re.Match) -> str:
        level = min(int(match.group(1)) + 1, 6)
        heading_id = match.group(2)
        if not heading_id.startswith(prefix + "-"):
            heading_id = "%s-%s" % (prefix, heading_id)
        return '<h%d id="%s">%s</h%d>' % (level, heading_id, match.group(3), level)

    return re.sub(r'<h([1-6]) id="([^"]*)">(.*?)</h\1>', replace, html, flags=re.DOTALL)


def render_packaging() -> str:
    guides = '\n'.join(
        demote_headings(render_markdown(ROOT / "packaging" / package / "README.md"), prefix)
        for package, prefix in (
            ("flatpak", "flatpak"),
            ("debian", "debian"),
            ("rpm", "fedora"),
            ("arch", "arch"),
        )
    )
    return '<h1 id="packaging">Packaging</h1>\n%s' % guides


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
    out.append('      </aside>')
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
        "index": (WEBSITE / "pages/index.html").read_text(encoding="utf-8"),
        "docs": render_docs_hub(),
        "docs-cli": docs_layout("docs-cli", add_toc(render_man(ROOT / "data/nuvashalauncher.1"))),
        "docs-packaging": docs_layout("docs-packaging", add_toc(render_packaging())),
        "changelog": render_md(ROOT / "CHANGELOG.md"),
    }
    for name, path in DOC_SOURCES.items():
        contents[name] = docs_layout(name, add_toc(render_markdown(path)))
    return contents


def main() -> None:
    version = (ROOT / "VERSION").read_text().strip()
    template = (WEBSITE / "template.html").read_text(encoding="utf-8")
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
