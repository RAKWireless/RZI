# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Check that each official sample carries the same application-owned boot settings."""

import unittest
from pathlib import Path

SAMPLES = Path(__file__).resolve().parents[2] / "samples"


def settings(path):
    return [
        line
        for raw in path.read_text(encoding="utf-8").splitlines()
        if (line := raw.strip()) and (not line.startswith("#") or line.endswith(" is not set"))
    ]


class SampleBootTests(unittest.TestCase):
    def test_sample_boot_settings(self):
        # AT is a comparison point only. Each sample must build outside the repository.
        reference = settings(SAMPLES / "at/sysbuild/mcuboot.conf")
        self.assertIn("CONFIG_MCUBOOT_LOG_LEVEL_OFF=y", reference)
        self.assertIn("CONFIG_BOOT_BANNER=n", reference)
        for manifest in sorted(SAMPLES.rglob("sample.yaml")):
            app = manifest.parent
            with self.subTest(sample=app.relative_to(SAMPLES)):
                prj = settings(app / "prj.conf")
                self.assertIn("CONFIG_RZI=y", prj)
                self.assertIn("CONFIG_RZI_MCUBOOT=y", prj)
                self.assertCountEqual(
                    settings(app / "sysbuild.conf"),
                    ["SB_CONFIG_BOOTLOADER_MCUBOOT=y", "SB_CONFIG_MERGED_HEX_FILES=y"],
                )
                self.assertEqual(settings(app / "sysbuild/mcuboot.conf"), reference)
                # Each board supplies its own flash-compatible default.
                kconfig = app / "Kconfig.sysbuild"
                if kconfig.exists():
                    self.assertNotIn("choice MCUBOOT_MODE", settings(kconfig))
