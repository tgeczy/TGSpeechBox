"""The readme names the NVDA versions the add-on's manifest does.

It went on saying 2023.2 (and Windows 7) for ten months after the manifest
asked for 2024.1, which NVDA enforces when the add-on is installed.
"""
from __future__ import annotations

import pathlib
import re

REPO = pathlib.Path(__file__).resolve().parents[1]


def test_the_readme_has_the_manifests_nvda_versions():
    manifest = (REPO / "nvdaAddon" / "manifest.ini").read_text(encoding="utf-8")
    oldest = re.search(r"^minimumNVDAVersion\s*=\s*([\d.]+)", manifest, re.M).group(1)
    newest = re.search(r"^lastTestedNVDAVersion\s*=\s*([\d.]+)", manifest, re.M).group(1)
    ranges = re.findall(r"supports NVDA(?: versions)? (\d{4}\.\d+) to (\d{4}\.\d+)", (REPO / "readme.md").read_text(encoding="utf-8"))
    assert len(ranges) == 2 and set(ranges) == {(oldest, newest)}
