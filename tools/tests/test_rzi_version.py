# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Check the SDK version shared by the firmware build and release tools."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class VersionTests(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.changelog = root / "CHANGELOG.md"
        self.header = root / "build/rzi/version_generated.h"
        self.script = root / "tools/builds/rzi_version.py"
        self.script.parent.mkdir(parents=True)
        shutil.copyfile(Path(__file__).parents[1] / "builds/rzi_version.py", self.script)

    def generate(self, *args, check=True):
        return subprocess.run(
            [sys.executable, self.script, *args], capture_output=True, text=True, check=check
        )

    def test_first_version_and_incremental_update(self):
        released = "## V1.2.3 - 2026-01-10\n"
        self.changelog.write_text(released, encoding="utf-8")
        self.generate("--header", self.header)
        self.assertIn('#define RZI_VERSION_STRING "1.2.3"', self.header.read_text())

        self.changelog.write_text(
            "# Changelog\n\n## V2.10.0-rc.1 - Unreleased\n\n" + released, encoding="utf-8"
        )
        self.assertEqual(self.generate().stdout.strip(), "2.10.0-rc.1")
        self.generate("--header", self.header)
        header = self.header.read_text()
        self.assertIn('#define RZI_VERSION_STRING "2.10.0-rc.1"', header)
        for name, value in (("MAJOR", 2), ("MINOR", 10), ("PATCH", 0)):
            self.assertRegex(header, rf"(?m)^#define RZI_VERSION_{name} +{value}$")

    def test_invalid_or_missing_heading_fails_without_falling_back(self):
        for text in ("# Changelog\n", "## V1.2 - Unreleased\n## V1.0.0 - 2026-01-10\n"):
            with self.subTest(text=text):
                self.changelog.write_text(text, encoding="utf-8")
                result = self.generate("--header", self.header, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("CHANGELOG.md", result.stderr)
                self.assertFalse(self.header.exists())
