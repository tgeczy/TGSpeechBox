"""Tuning.md says what the frontend does.

The guide is written by hand and the settings are read in mergeSettings
(src/frontend/pack.cpp), and nothing kept them together.  Before 3.10:

- two example blocks, ``phraseFinalLengthening:`` and ``nasalization:``, were
  not read at all, and three names inside other blocks were not the names the
  code reads (``shortVowelCeilingMs`` for ``shortVowelCeiling``).  A setting
  the frontend does not know is skipped without a word, so a pack copied from
  the guide did nothing;
- 39 settings that work were named nowhere;
- some defaults were not the defaults in pack.h.

The names are read out of the code as test_pack_settings_are_read.py reads
them for the packs themselves.
"""
from __future__ import annotations

import pathlib
import re
import textwrap

import pytest

from test_pack_settings_are_read import REPO, frontend_keys, merge_settings_source, unread_keys

GUIDE = (REPO / "Tuning.md").read_text(encoding="utf-8")
PACK_H = (REPO / "src" / "frontend" / "pack.h").read_text(encoding="utf-8")
FLAT_HEADING = "## Flat names of nested settings"

#: The first keys of examples that are not about ``settings:``.
NOT_SETTINGS = {"voiceProfiles", "normalization", "preReplacements", "replacements", "intonation", "phonemes",
                "rules", "name", "classes", "transforms", "toneContours", "skipReplacements", "inherits"}


def _examples():
    """(line, yaml text) of each example that shows settings, under ``settings:``."""
    out = []
    for m in re.finditer(r"^```ya?ml\n(.*?)^```", GUIDE, re.S | re.M):
        body = textwrap.dedent(m.group(1))
        keys = re.findall(r"^([A-Za-z_]\w*):", body, re.M)
        if not keys or keys[0] in NOT_SETTINGS or re.search(r"^- ", body, re.M):
            continue
        if keys[0] != "settings":
            body = "settings:\n" + textwrap.indent(body, "  ")
        out.append((GUIDE[:m.start()].count("\n") + 1, body))
    return out


def _fields():
    """{LanguagePack field: its default in pack.h, as written}."""
    return dict(re.findall(r"^\s*(?:double|bool|int|std::string)\s+(\w+)\s*=\s*([^;]+);", PACK_H, re.M))


def _flat_fields():
    """{flat key: the LanguagePack field it sets}."""
    return dict(re.findall(r'\bget(?:Num|Bool|Str)\(\s*"(\w+)"\s*,\s*lp\.(\w+)', merge_settings_source()))


def flat_and_nested():
    """{flat key: the dotted path that sets the same field}, for settings that have both."""
    src = merge_settings_source()
    paths = {v: k for v, k in re.findall(r'\b(\w+)\s*=\s*settings\.get\("(\w+)"\)', src)}
    for var, parent, key in re.findall(r'\b(\w+)\s*=\s*(\w+)->get\("(\w+)"\)', src):
        if parent in paths and var not in paths:
            paths[var] = f"{paths[parent]}.{key}"
    nested = {}
    for var, key, field in re.findall(r'From\(\s*\*?(\w+)\s*,\s*"(\w+)"\s*,\s*lp\.(\w+)', src):
        if var in paths:
            nested.setdefault(field, f"{paths[var]}.{key}")
    return {flat: nested[field] for flat, field in _flat_fields().items() if field in nested}


def _number(text):
    try:
        return float(text.strip().rstrip("f"))
    except ValueError:
        return {"true": True, "false": False}.get(text.strip(), text.strip().strip('"'))


def test_the_guide_and_the_code_are_found():
    assert len(_examples()) > 30
    assert len(_flat_fields()) > 300 and len(_fields()) > 300
    assert flat_and_nested()["lengthContrastShortVowelCeilingMs"] == "lengthContrast.shortVowelCeiling"


@pytest.mark.parametrize("line,body", _examples(), ids=lambda v: f"line{v}" if isinstance(v, int) else "")
def test_an_example_that_is_copied_works(line, body, tmp_path):
    pack = tmp_path / "example.yaml"
    pack.write_text(body, encoding="utf-8")
    assert unread_keys(pack) == [], f"Tuning.md, the example at line {line}"


def test_every_setting_is_in_the_guide():
    missing = sorted(k for k in frontend_keys()[()] if not re.search(rf"\b{k}\b", GUIDE))
    assert missing == []


def test_the_defaults_in_the_guide_are_the_codes():
    fields, wrong = _fields(), []
    for flat, field in _flat_fields().items():
        for stated in re.findall(rf"^\s*- `{flat}` \((?:number|bool|string)[^)]*?default `([^`]*)`", GUIDE, re.M):
            if field in fields and _number(stated) != _number(fields[field]):
                wrong.append(f"{flat}: the guide says {stated}, pack.h {fields[field]}")
    assert wrong == []


def test_the_guide_says_which_of_the_two_wins():
    """The one read last.  The guide names the blocks where that is the flat key."""
    src, flat_wins = merge_settings_source(), set()
    for flat, path in flat_and_nested().items():
        field = _flat_fields()[flat]
        as_flat = max(m.start() for m in re.finditer(rf'\bget(?:Num|Bool|Str)\(\s*"{flat}"', src))
        in_block = max(m.start() for m in re.finditer(rf'From\(\s*\*?\w+\s*,\s*"\w+"\s*,\s*lp\.{field}\b', src))
        if as_flat > in_block:
            flat_wins.add(path.split(".")[0])
    said = re.search(r"the block wins, except in (.*?), where the flat key does", GUIDE)
    assert set(re.findall(r"`(\w+)`", said.group(1))) == flat_wins


def test_the_table_of_flat_names_is_the_codes():
    section = GUIDE[GUIDE.index(FLAT_HEADING):] if FLAT_HEADING in GUIDE else ""
    listed = dict(re.findall(r"^\| `(\w+)` \| `([\w.]+)` \|$", section, re.M))
    assert listed == flat_and_nested()
