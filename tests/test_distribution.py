#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""First-party source licensing and retained upstream protocol boundaries."""
import hashlib
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
PROTOCOLS = {
    'xdg-shell.xml': 'b72112a7a1f9b2ad94ffa59468753ced568d6e7b2069df94a9d437e488b8506e',
    'xdg-output-unstable-v1.xml': '363d547c3eefe8959160cac903ff90b311d4b183005557d73640d9df2cfd7f79',
    'wlr-layer-shell-unstable-v1.xml': '3f50c13c74a12b760e1f02164396789abe6fce3c53241b71857315dab1819375',
    'fractional-scale-v1.xml': '5941de5d28f427ecdadddc8623a6f6af0a30b0ab4726847236ba7a7652b81316',
    'viewporter.xml': 'd5da5c61107c53062c7a73093bd72676a0d643fa04eb1867411126600a75fc54',
}


class Distribution(unittest.TestCase):
    def test_license_and_source_markers(self):
        license_text = (ROOT / 'LICENSE').read_text()
        self.assertTrue(license_text.startswith('MIT License\n'))
        self.assertIn('Permission is hereby granted, free of charge', license_text)
        self.assertIn('THE SOFTWARE IS PROVIDED "AS IS"', license_text)
        paths = [ROOT / 'Makefile']
        for directory in ['src', 'include', 'tests']:
            paths.extend(p for p in (ROOT / directory).rglob('*')
                         if p.suffix in {'.c', '.h', '.py', '.sh'})
        for path in paths:
            with self.subTest(file=str(path.relative_to(ROOT))):
                self.assertIn('SPDX-License-Identifier: MIT',
                              '\n'.join(path.read_text().splitlines()[:3]))
        self.assertTrue((ROOT / 'docs/LICENSE-AUTHORITY.md').is_file())

    def test_upstream_protocols_unchanged(self):
        if not (ROOT / 'protocols').exists():
            return
        for name, digest in PROTOCOLS.items():
            with self.subTest(protocol=name):
                data = (ROOT / 'protocols' / name).read_bytes()
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)
                self.assertIn(b'<copyright>', data)
        self.assertEqual({p.name for p in (ROOT / 'protocols').glob('*.xml')},
                         set(PROTOCOLS))


if __name__ == '__main__':
    unittest.main()
