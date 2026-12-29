# SPDX-License-Identifier: GPL-3.0-only
"""Validate the Mallard source and render it in the website staging area."""

from copy import deepcopy
import os
from urllib.parse import unquote, urlsplit
from pathlib import Path
import subprocess
import sys
from xml.etree import ElementTree

from lxml import html

root = Path(__file__).resolve().parents[2]
source = root / 'help' / 'C'
pages = (source.parent / 'pages').read_text().splitlines()
if sorted(pages) != sorted(p.name for p in source.glob('*.page')):
    sys.exit('help/pages must list every published .page exactly once')

schema = os.environ.get('MALLARD_SCHEMA', '/usr/share/xml/mallard/1.0/mallard-1.0.rng')
for page in pages:
    path = source / page
    if ElementTree.parse(path).getroot().get('id') != path.stem:
        sys.exit(f'Page ID must match the filename in {path}')
    subprocess.run(['xmllint', '--nonet', '--noout', '--relaxng', schema, path], check=True)
for check in ('ids', 'links', 'media', 'orphans'):
    subprocess.run(['yelp-check', check, source], check=True)

site = Path(sys.argv[1])
output = site / 'help'
output.mkdir()
shell_path = site / 'help-shell.html'
shell = html.fromstring(shell_path.read_bytes())
shell_path.unlink()


# Rebase the site navigation and assets before inserting article-relative links.
def from_help(url):
    if url.startswith(('#', '/')) or urlsplit(url).scheme:
        return url
    return '../' + url


shell.rewrite_links(from_help)
subprocess.run(['yelp-build', 'html', '-o', output, source], check=True)
for page in pages:
    path = output / Path(page).with_suffix('.html')
    guide = html.fromstring(path.read_bytes())
    document = deepcopy(shell)
    body = document.find('.//article')
    body.classes.add('mallard')
    document.find('.//title').text = guide.findtext('.//title') + ' - Nuvasha Launcher'
    trail = guide.find('.//div[@class="trails"]')
    if trail is not None:
        body.append(trail)
    body.extend(list(guide.find('.//article')))

    # Reuse the documentation hub's cards for Yelp's automatically grouped topics.
    for grid in body.find_class('links-divs'):
        grid.classes.add('docs-cards')
        for link in grid.iter('a'):
            link.classes.add('docs-card')
            for span in link.findall('span'):
                if 'linkdiv-dash' in span.classes:
                    link.remove(span)
                elif 'title' in span.classes:
                    span.tag = 'h3'
                elif 'desc' in span.classes:
                    span.tag = 'p'
    for filename in body.find_class('file'):
        filename.tag = 'code'
    path.write_bytes(html.tostring(document, encoding='utf-8', doctype='<!doctype html>'))

# These assets belong to the standalone Yelp shell.
for asset in ('C.css', 'highlight.pack.js', 'yelp.js'):
    (output / asset).unlink(missing_ok=True)

# Keep old documentation bookmarks usable without maintaining duplicate guides.
for old, target in [('overview', 'help/index'), ('reference', 'help/backups'),
                    ('troubleshooting', 'help/troubleshooting')]:
    (site / f'docs-{old}.html').write_text(
        '<!doctype html><html lang="en"><meta charset="utf-8"><title>Nuvasha Help</title>'
        f'<body data-target="{target}.html"><script src="help-redirect.js"></script>'
        f'<p><a href="{target}.html">Open Nuvasha Help</a></p>'
        '<p><a href="docs-install.html">Installation</a> · '
        '<a href="docs-cli.html">Command line</a></p></body></html>')

(site / 'help-redirect.js').write_bytes((root / 'website/resources/help-redirect.js').read_bytes())


# Existing bookmarks for pages merged into the contributor guides.
for old, target in {
    'security': 'contributing#security',
    'conduct': 'contributing#code-of-conduct',
    'development': 'contributing',
    'development-structure': 'architecture',
    'development-features': 'contributing#change-a-feature',
    'development-core': 'architecture',
    'development-ui': 'architecture#interface-and-state',
    'development-conventions': 'contributing#change-a-feature',
    'development-errors': 'architecture#background-work',
}.items():
    name, _, section = target.partition('#')
    url = f'docs-{name}.html' + (f'#{section}' if section else '')
    (site / f'docs-{old}.html').write_text(
        '<!doctype html><html lang="en"><meta charset="utf-8"><title>Nuvasha</title>'
        f'<meta http-equiv="refresh" content="0; url={url}">'
        f'<a href="{url}">Open the updated guide</a></html>')


documents = {p.resolve(): html.fromstring(p.read_bytes()) for p in site.rglob('*.html')}
for path, document in documents.items():
    for url in document.xpath('//@href | //@src'):
        link = urlsplit(url)
        if link.scheme or link.netloc:
            continue
        target = (path.parent / unquote(link.path)).resolve() if link.path else path
        if not target.is_relative_to(site.resolve()) or not target.is_file():
            sys.exit(f'{path.name} has a missing local target: {url}')
        if link.fragment and target in documents and not documents[target].xpath(
                '//*[@id=$fragment]', fragment=unquote(link.fragment)):
            sys.exit(f'{path.name} has a missing section: {url}')
