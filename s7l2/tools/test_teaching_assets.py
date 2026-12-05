#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise installed teaching links and packaging failure cases in temp dirs."""
from pathlib import Path
import tempfile
import unittest

from teaching_assets import check, copy


class TeachingAssetsTest(unittest.TestCase):
    def test_relocated_copy_and_missing_assets(self):
        source = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory(prefix='s7-teaching-package-') as temporary:
            root = Path(temporary)
            stage = root / 'stage/share/s7'
            report = copy(source, stage)
            self.assertEqual(report['core_guides'], 24)
            self.assertEqual(report['core_diagrams'], 24)
            self.assertEqual(report['later_guides'], 24)
            self.assertEqual(report['later_diagrams'], 24)
            self.assertGreater(report['offline_links_checked'], 100)
            self.assertGreater(report['development_links_excluded'], 0)
            for directory in ('education',):
                for asset in (source / directory).rglob('*'):
                    if asset.suffix in ('.md', '.s7diagram'):
                        self.assertEqual(asset.read_bytes(), (stage / asset.relative_to(source)).read_bytes())
            moved = root / 'relocated/share/s7'
            moved.parent.mkdir(parents=True)
            stage.rename(moved)
            self.assertEqual(check(moved), report)
            guide = moved / 'education/labs/SP14-coherent-am/README.md'
            text = guide.read_text()
            guide.write_text(text + '\n[Missing reading](missing.md)\n')
            with self.assertRaisesRegex(ValueError, 'Broken offline teaching link'):
                check(moved)
            guide.write_text(text)
            guide.unlink()
            with self.assertRaisesRegex(ValueError, '24 named core guides'):
                check(moved)
            guide.write_text(text)
            unlisted = moved / 'education/labs/XX01-unlisted'
            unlisted.mkdir()
            (unlisted / 'README.md').write_text('# Unlisted\n')
            with self.assertRaisesRegex(ValueError, 'unlisted lab'):
                check(moved)
            (unlisted / 'README.md').unlink()
            unlisted.rmdir()
            # The later labs are in the 0.2.0 target too: a package must not drop one.
            later = moved / 'education/labs/IN08-time-delay/README.md'
            later_text = later.read_text()
            later.unlink()
            with self.assertRaisesRegex(ValueError, r"Missing later lab guides: \['IN08'\]"):
                check(moved)
            later.write_text(later_text)
            later_diagram = moved / 'education/labs/IN08-time-delay/in08_time_delay.s7diagram'
            later_bytes = later_diagram.read_bytes()
            later_diagram.unlink()
            with self.assertRaisesRegex(ValueError, r"Missing later lab diagrams: \['IN08'\]"):
                check(moved)
            later_diagram.write_bytes(later_bytes)
            self.assertEqual(check(moved), report)
            # Studio Help opens a linked diagram; each guide must link its own.
            name = 'fn08_energy_drift.s7diagram'
            linked = moved / 'education/labs/FN08-energy-drift/README.md'
            linked_text = linked.read_text()
            self.assertIn(f'Open [{name}]({name})', linked_text)
            linked.write_text(linked_text.replace(f'[{name}]({name})', f'**{name}**'))
            with self.assertRaisesRegex(ValueError, f'does not link {name}'):
                check(moved)
            linked.write_text(f'Start from {name}.\n\n' + linked_text)
            with self.assertRaisesRegex(ValueError, f'names {name} before linking it'):
                check(moved)
            linked.write_text(linked_text)
            track = moved / 'education/mit-sdr/SDR01/README.md'
            track_text = track.read_text()
            track.write_text(track_text.replace('(iq_rotation.s7diagram)', '(other.md)'))
            with self.assertRaisesRegex(ValueError, 'SDR01/README.md does not link iq_rotation.s7diagram'):
                check(moved)
            track.write_text(track_text)
            self.assertEqual(check(moved), report)
            diagram = moved / 'education/labs/SP14-coherent-am/sp14_coherent_am.s7diagram'
            diagram.unlink()
            with self.assertRaisesRegex(ValueError, '24 named core diagrams'):
                check(moved)

    def test_copy_excludes_caches_and_rejects_overlap(self):
        source = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory(prefix='s7-teaching-cache-') as temporary:
            root = Path(temporary)
            staging_source = root / 'source'
            copy(source, staging_source)
            cache = staging_source / 'education/labs/__pycache__'
            cache.mkdir()
            (cache / 'cached.pyc').write_bytes(b'cache')
            (staging_source / 'education/cached.pyo').write_bytes(b'cache')
            package = root / 'package'
            copy(staging_source, package)
            self.assertFalse((package / 'education/labs/__pycache__').exists())
            self.assertFalse((package / 'education/cached.pyo').exists())
            leaked = package / 'education/leaked.pyc'
            leaked.write_bytes(b'cache')
            with self.assertRaisesRegex(ValueError, 'Python cache included'):
                check(package)
            leaked.unlink()
            with self.assertRaisesRegex(ValueError, 'already exists'):
                copy(staging_source, package)
            with self.assertRaisesRegex(ValueError, 'overlaps'):
                copy(staging_source, staging_source / 'examples/package')


if __name__ == '__main__':
    unittest.main()
