"""The license notices say what the license is.

TGSpeechBox is MIT.  It was forked from NV Speech Player, which NV Access
released under the GPL version 2, and in February 2026 NV Access gave written
permission to release the original portions under MIT, on the condition that
their copyright notices and attribution stay in the source.  Issue #228 asked
how the project can be MIT, because nothing in the readme said so, and three
files still carried the old GPL v2 header: speechPlayer.py, sconstruct and
src/sconscript.

Held here:
- no file in the repository declares the GPL version 2 any more;
- every source file that carries NV Access's 2014 copyright also says it is
  under the MIT License, and that copyright line is never dropped from a file
  that came from NV Speech Player;
- the readme explains the relicensing, and its copyright line matches the
  LICENSE file.

The GPLv3 files (the hosts that link eSpeak NG) are a separate matter, set
out in the readme's "What's GPLv3", and are not touched here.
"""
from __future__ import annotations

import pathlib
import re
import subprocess

REPO = pathlib.Path(__file__).resolve().parents[1]
NV_ACCESS = "Copyright 2014 NV Access Limited"
TEXT_SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".py", ".md", ".txt", ".yaml", ".kt", ".swift", ".sh", ".iss", ""}
#: How many lines from the top count as the header.
HEADER_LINES = 15


def _tracked():
    out = subprocess.run(["git", "-C", str(REPO), "ls-files"], capture_output=True, check=True, text=True).stdout
    for rel in out.splitlines():
        p = REPO / rel
        if p.is_file() and p.suffix.lower() in TEXT_SUFFIXES and not rel.startswith(("deps/", "resources/")):
            yield rel, p


def _head(p):
    try:
        with open(p, encoding="utf-8", errors="replace") as f:
            return "".join(next(f, "") for _ in range(HEADER_LINES))
    except OSError:
        return ""


def test_no_file_declares_the_gpl_version_2():
    gpl2 = re.compile(r"GPL\s*v?2\b|GPL-2|General Public License,? version 2", re.I)
    found = []
    for rel, p in _tracked():
        if rel == "tests/test_license_notices.py":
            continue
        text = p.read_text(encoding="utf-8", errors="replace")
        for n, line in enumerate(text.splitlines(), 1):
            # The readme may name the upstream project's license; nothing
            # else may claim it.
            if gpl2.search(line) and rel != "readme.md":
                found.append(f"{rel}:{n}: {line.strip()[:100]}")
    assert not found, "files still under the GPL v2 header:\n" + "\n".join(found)


def test_files_with_nv_access_copyright_say_mit():
    checked = 0
    for rel, p in _tracked():
        head = _head(p)
        if NV_ACCESS in head:
            checked += 1
            assert "MIT License" in head, f"{rel} carries NV Access's copyright but does not say MIT"
    assert checked >= 10, "the NV Access notices were not found: has the header format changed?"


def test_the_python_wrapper_keeps_its_nv_access_notice():
    """speechPlayer.py came from NV Speech Player: the notice is a condition
    of the permission, so changing the header must not drop it."""
    for name in ("speechPlayer.py", "sconstruct", "src/sconscript"):
        head = _head(REPO / name)
        assert NV_ACCESS in head, f"{name} lost NV Access's copyright notice"
        assert "MIT License" in head, name


def test_the_readme_explains_the_relicensing():
    readme = (REPO / "readme.md").read_text(encoding="utf-8")
    section = readme[readme.index("## License and copyright"):readme.index("## Background")]
    flat = " ".join(section.split())
    assert "NV Access" in flat and "permission" in flat, "the readme does not say NV Access gave permission"
    assert "GPL" in flat and "MIT" in flat
    assert "February 2026" in flat
    # Its copyright line names the same holders as the LICENSE file.
    license_text = (REPO / "LICENSE").read_text(encoding="utf-8")
    assert "Copyright (c) 2014 NV Access Limited" in license_text
    assert "Copyright (c) 2014 NV Access Limited" in flat


def test_the_readme_names_the_driver_folder_that_exists():
    readme = (REPO / "readme.md").read_text(encoding="utf-8")
    for path in re.findall(r"\(`([A-Za-z0-9_./-]+/)`\)", readme):
        assert (REPO / path).exists(), f"the readme names {path}, which is not in the repository"
