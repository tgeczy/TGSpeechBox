"""tools/compile_mo.py leaves out what is not translated, as GNU msgfmt does.

It wrote every entry of the .po into the .mo, untranslated ones too, as an
empty translation.  gettext then hands back that empty string, so NVDA would
show those labels and messages as nothing at all: the same blank labels as
in #154, made by the tool meant to compile the fix.  A fuzzy entry (a
translation not yet checked) must not be used either.  The header entry,
which carries the charset, stays.
"""
from __future__ import annotations

import gettext
import importlib.util
import pathlib

REPO = pathlib.Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location("compile_mo", REPO / "tools" / "compile_mo.py")
compile_mo = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(compile_mo)

PO = r'''msgid ""
msgstr ""
"Content-Type: text/plain; charset=UTF-8\n"

#: a.py:1
msgid "Translated"
msgstr "Lefordítva"

#: a.py:2
msgid "Not translated"
msgstr ""

#: a.py:3
#, fuzzy
msgid "Not checked"
msgstr "Nem ellenőrzött"

#, python-format, fuzzy
msgid "Also not checked"
msgstr "Ez sem"

msgid "Two\nlines with a {}"
msgstr "Két\nsor egy {} jellel"
'''


def _compiled(tmp_path):
    po, mo = tmp_path / "nvda.po", tmp_path / "nvda.mo"
    po.write_text(PO, encoding="utf-8")
    compile_mo.compile_mo(str(po), str(mo))
    with open(mo, "rb") as f:
        return gettext.GNUTranslations(f)


def test_a_translated_entry_is_in_the_mo(tmp_path):
    t = _compiled(tmp_path)
    assert t.gettext("Translated") == "Lefordítva"
    assert t.gettext("Two\nlines with a {}") == "Két\nsor egy {} jellel"


def test_an_untranslated_entry_falls_back_to_english(tmp_path):
    t = _compiled(tmp_path)
    assert t.gettext("Not translated") == "Not translated", "an untranslated label would be shown as nothing"
    assert "Not translated" not in t._catalog


def test_a_fuzzy_entry_falls_back_to_english(tmp_path):
    t = _compiled(tmp_path)
    assert t.gettext("Not checked") == "Not checked"
    assert t.gettext("Also not checked") == "Also not checked"


def test_the_header_and_its_charset_stay(tmp_path):
    t = _compiled(tmp_path)
    assert t.info().get("content-type", "").lower().endswith("charset=utf-8")
