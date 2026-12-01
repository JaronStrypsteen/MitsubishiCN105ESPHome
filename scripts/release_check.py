#!/usr/bin/env python3
"""Validate a release tag and print its changelog section.

Usage: python scripts/release_check.py v2026.11.1 > release-notes.md
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "custom_components" / "mitsubishi_climate_proxy" / "manifest.json"
CHANGELOG = ROOT / "CHANGELOG.md"


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: release_check.py <vX.Y.Z>", file=sys.stderr)
        return 2

    tag = sys.argv[1].strip()
    if not tag.startswith("v") or len(tag) < 2:
        print(f"release tag must start with 'v': {tag!r}", file=sys.stderr)
        return 2
    version = tag[1:]

    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    actual = manifest.get("version")
    if actual != version:
        print(
            f"manifest version {actual!r} does not match release tag {version!r}",
            file=sys.stderr,
        )
        return 1

    changelog = CHANGELOG.read_text(encoding="utf-8")
    heading = re.search(
        rf"^## \[?{re.escape(version)}\]?(?:\s+-.*)?$",
        changelog,
        re.MULTILINE,
    )
    if heading is None:
        print(f"CHANGELOG.md has no '## [{version}]' section", file=sys.stderr)
        return 1

    body_start = heading.end()
    next_heading = re.search(r"^## ", changelog[body_start:], re.MULTILINE)
    body_end = body_start + next_heading.start() if next_heading else len(changelog)
    notes = changelog[body_start:body_end].strip()
    if not notes:
        print(f"CHANGELOG.md section for {version} is empty", file=sys.stderr)
        return 1

    print(notes)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
