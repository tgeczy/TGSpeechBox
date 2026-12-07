"""The readme's language list is the packs that ship (#230).

The readme said "26+ languages" with no list, so nobody could check the
number against packs/lang/, and a reader counted 30.  It now lists them,
and the count in its first line is the length of that list.

A language counts when it has a pack in packs/lang/ that can be chosen:
not "default", and not a base pack whose regional packs are listed
instead ("en" under en-us, en-gb...).  The Linux module lists its voices
by the same rule (src/platforms/speechd/sd_tgsb.cpp, LIST VOICES).
"""
from __future__ import annotations

import pathlib
import re

REPO = pathlib.Path(__file__).resolve().parents[1]
README = (REPO / "readme.md").read_text(encoding="utf-8")


def _shipped_tags() -> set[str]:
    tags = {p.stem for p in (REPO / "packs" / "lang").glob("*.yaml")} - {"default"}
    return {t for t in tags if "-" in t or not any(o.startswith(t + "-") for o in tags)}


def _section(title: str) -> str:
    m = re.search(rf"^## {re.escape(title)}\n(.*?)(?=^## |\Z)", README, re.M | re.S)
    assert m, f"no '## {title}' section in readme.md"
    return m.group(1)


def _listed_tags() -> list[str]:
    return re.findall(r"^- `([a-z]{2,3}(?:-[a-z]{2})?)` ", _section("Languages"), re.M)


def test_the_rule_finds_the_packs_it_should():
    tags = _shipped_tags()
    assert {"en-us", "en-gb", "es-mx", "es-es", "pt-br", "pt-pt", "hu"} <= tags
    assert not {"default", "en", "es", "pt"} & tags


def test_every_shipped_language_is_listed_once():
    listed = _listed_tags()
    assert len(listed) == len(set(listed)), "a language is listed twice"
    assert set(listed) == _shipped_tags()


def test_the_list_is_in_tag_order():
    listed = _listed_tags()
    assert listed == sorted(listed)


def test_the_count_in_the_first_line_is_the_list():
    first = README.splitlines()[2]
    m = re.search(r"(\d+)\+? languages", first)
    assert m, first
    assert int(m.group(1)) == len(_shipped_tags())
    assert "+ languages" not in first, "a count with a plus cannot be checked"
