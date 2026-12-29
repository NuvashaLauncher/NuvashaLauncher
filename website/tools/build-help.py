# SPDX-License-Identifier: GPL-3.0-only
"""Validate the Mallard source and render it in the website staging area."""

from html.parser import HTMLParser
import os
from urllib.parse import unquote, urlsplit
from pathlib import Path
import subprocess
import sys
from xml.etree import ElementTree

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
style = root / 'website' / 'templates' / 'help.xsl'
subprocess.run(['yelp-build', 'html', '-x', style, '-o', output, source], check=True)
for page in pages:
    if not (output / Path(page).with_suffix('.html')).is_file():
        sys.exit(f'Missing HTML for {page}')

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


class PageLinks(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.ids = set()
        self.urls = []
        self.feed(path.read_text())
        self.close()

    def handle_starttag(self, tag, attrs):
        for key, value in attrs:
            if key == 'id':
                self.ids.add(value)
            elif key in ('href', 'src') and value:
                self.urls.append(value)


documents = {p.resolve(): PageLinks(p) for p in site.rglob('*.html')}
for path, document in documents.items():
    for url in document.urls:
        link = urlsplit(url)
        if link.scheme or link.netloc:
            continue
        target = (path.parent / unquote(link.path)).resolve() if link.path else path
        if not target.is_relative_to(site.resolve()) or not target.is_file():
            sys.exit(f'{path.name} has a missing local target: {url}')
        if link.fragment and target in documents and unquote(link.fragment) not in documents[target].ids:
            sys.exit(f'{path.name} has a missing section: {url}')
