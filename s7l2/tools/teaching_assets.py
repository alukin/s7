#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy or check the offline teaching trees at a package's share/s7 root."""
import argparse
import json
from pathlib import Path
import re
import shutil
from urllib.parse import unquote, urlsplit


CORE_IDS = {*(f'FN{i:02}' for i in range(1, 7)),
            *(f'CT{i:02}' for i in range(1, 9)),
            *(f'SP{i:02}' for i in (1, 3, 5, 6, 7, 8, 9, 10, 11, 14))}
# Later-syllabus labs (education/CORE_MANIFEST.md): in the 0.2.0 target since
# the maintainer's decision of 2026-11-30, so a package must ship them too.
LATER_IDS = {*(f'FN{i:02}' for i in range(7, 11)),
             *(f'CT{i:02}' for i in range(9, 15)),
             *(f'SP{i:02}' for i in (2, 4, 12, 13, 15, 16)),
             *(f'IN{i:02}' for i in range(1, 9))}
TREES = ('examples', 'education', 'docs')


def require_diagram_links(guide, root):
    """Each diagram beside a guide is a link where the prose first names it.

    Studio Help opens a linked .s7diagram, so students can open the lab's
    diagram from its text. Shell commands in fenced code blocks are skipped.
    """
    text = re.sub(r'```.*?```', lambda m: ' ' * len(m.group()), guide.read_text(encoding='utf-8'), flags=re.S)
    spans = [m.span() for m in re.finditer(r'\[[^\]]*\]\([^)]*\)', text)]
    for diagram in sorted(guide.parent.glob('*.s7diagram')):
        first = text.find(diagram.name)
        if not any(link.endswith(f']({diagram.name})') for link in re.findall(r'\[[^\]]*\]\([^)]*\)', text)):
            raise ValueError(f'{guide.relative_to(root)} does not link {diagram.name}')
        if first >= 0 and not any(start <= first < end for start, end in spans):
            raise ValueError(f'{guide.relative_to(root)} names {diagram.name} before linking it')


def check(root):
    root = Path(root).resolve()
    guides = sorted((root / 'education/labs').glob('*/README.md'))
    ids = [guide.parent.name.split('-', 1)[0] for guide in guides]
    core_ids = [i for i in ids if i in CORE_IDS]
    if set(core_ids) != CORE_IDS or len(core_ids) != len(CORE_IDS):
        raise ValueError(f'Expected the 24 named core guides; found {ids}')
    if missing := sorted(LATER_IDS - set(ids)):
        raise ValueError(f'Missing later lab guides: {missing}')
    if unknown := [i for i in ids if i not in CORE_IDS | LATER_IDS]:
        raise ValueError(f'Guide for an unlisted lab: {unknown}')
    if len(set(ids)) != len(ids):
        raise ValueError(f'Duplicate lab guides: {ids}')
    diagrams = sorted((root / 'education/labs').glob('*/*.s7diagram'))
    diagram_ids = [path.name.split('_', 1)[0].upper() for path in diagrams]
    core_diagram_ids = [i for i in diagram_ids if i in CORE_IDS]
    if set(core_diagram_ids) != CORE_IDS or len(core_diagram_ids) != len(CORE_IDS):
        raise ValueError(f'Expected the 24 named core diagrams; found {diagram_ids}')
    if missing := sorted(LATER_IDS - set(diagram_ids)):
        raise ValueError(f'Missing later lab diagrams: {missing}')
    if unknown := [i for i in diagram_ids if i not in CORE_IDS | LATER_IDS]:
        raise ValueError(f'Diagram for an unlisted lab: {unknown}')
    if len(set(diagram_ids)) != len(diagram_ids):
        raise ValueError(f'Duplicate lab diagrams: {diagram_ids}')
    for diagram in diagrams:
        if not (diagram.parent / 'README.md').is_file():
            raise ValueError(f'Missing guide beside educational diagram: {diagram}')
        if diagram.name.split('_', 1)[0].upper() != diagram.parent.name.split('-', 1)[0]:
            raise ValueError(f'Educational diagram is in the wrong lab: {diagram}')
    for tree in TREES:
        if not (root / tree).is_dir():
            raise ValueError(f'Missing teaching tree: {tree}')
        if any(path.name == '__pycache__' or path.suffix in ('.pyc', '.pyo')
               for path in (root / tree).rglob('*')):
            raise ValueError(f'Python cache included in teaching tree: {tree}')
    tracks = sorted((root / 'education').glob('mit-*/*/README.md'))
    for guide in [*guides, *tracks]:
        require_diagram_links(guide, root)
    checked = 0
    development_links = 0
    for page in [root / 'education/index.md', *guides, *tracks]:
        for href in re.findall(r'\[[^\]]*\]\(([^)]+)\)', page.read_text(encoding='utf-8')):
            url = urlsplit(href)
            if url.scheme == 'qrc' and url.path.startswith('/s7studio/help/'):
                target = root / unquote(url.path.removeprefix('/s7studio/help/'))
            elif url.scheme or url.netloc or not url.path:
                continue
            else:
                target = (page.parent / unquote(url.path)).resolve()
            # References to C++ tests are source-development instructions.
            # They are deliberately not represented as installed SDK assets.
            if target.suffix not in ('.md', '.s7diagram'):
                development_links += 1
                continue
            if not target.is_relative_to(root) or not target.is_file():
                raise ValueError(f'Broken offline teaching link in {page.relative_to(root)}: {href}')
            checked += 1
    return {'core_guides': len(core_ids), 'core_diagrams': len(core_diagram_ids),
            'later_guides': len(ids) - len(core_ids), 'later_diagrams': len(diagram_ids) - len(core_diagram_ids),
            'offline_links_checked': checked, 'development_links_excluded': development_links}


def copy(source, destination):
    source, destination = Path(source).resolve(), Path(destination).resolve()
    # Never replace a source tree or recurse into one while copying it.
    if source.is_relative_to(destination) or any(
            destination.is_relative_to(source / tree) for tree in TREES):
        raise ValueError('Teaching destination overlaps a source tree')
    for tree in TREES:
        if (destination / tree).exists():
            raise ValueError(f'Teaching destination already exists: {destination / tree}')
    for tree in TREES:
        shutil.copytree(source / tree, destination / tree,
                        ignore=shutil.ignore_patterns('__pycache__', '*.pyc', '*.pyo'))
    return check(destination)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    copier = commands.add_parser('copy')
    copier.add_argument('source', type=Path)
    copier.add_argument('destination', type=Path)
    checker = commands.add_parser('check')
    checker.add_argument('root', type=Path)
    args = parser.parse_args()
    result = copy(args.source, args.destination) if args.command == 'copy' else check(args.root)
    print(json.dumps(result, indent=2))
