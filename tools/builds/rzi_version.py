# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Print the RZI SDK version or generate its C header from CHANGELOG.md."""

import argparse
import re
from pathlib import Path

CHANGELOG = Path(__file__).resolve().parents[2] / "CHANGELOG.md"
NUMBER = r"(0|[1-9][0-9]*)"
HEADING = re.compile(
    rf"## V({NUMBER}\.{NUMBER}\.{NUMBER}(?:-[0-9A-Za-z]+(?:[.-][0-9A-Za-z]+)*)?)"
    r"(?: - .+)?"
)


def read_version(path: Path) -> tuple[str, str, str, str]:
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("## "):
            match = HEADING.fullmatch(line.rstrip())
            if match:
                return match.groups()
            break
    raise SystemExit(f"{path}: expected first section like '## V1.2.3 - Unreleased'")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--header", type=Path, help="Write the generated C header")
    args = parser.parse_args()
    version, major, minor, patch = read_version(CHANGELOG)
    if not args.header:
        print(version)
        return

    content = f"""/* Generated from CHANGELOG.md. */
#ifndef RZI_VERSION_GENERATED_H
#define RZI_VERSION_GENERATED_H

#define RZI_VERSION_MAJOR  {major}
#define RZI_VERSION_MINOR  {minor}
#define RZI_VERSION_PATCH  {patch}
#define RZI_VERSION_STRING "{version}"

#endif /* RZI_VERSION_GENERATED_H */
"""
    if not args.header.exists() or args.header.read_text(encoding="utf-8") != content:
        args.header.parent.mkdir(parents=True, exist_ok=True)
        args.header.write_text(content, encoding="utf-8")


if __name__ == "__main__":
    main()
