"""Changing the voice in Orca keeps the language (#229).

The module offers every voice in every language.  It listed them under the
same name in each ("Benjamin" once per language, U.S. English first).  Orca
keeps a voice as a name with a language and finds it again by the name, so
it found the English "Benjamin": in its Preferences dialog, and in some
versions when it sets the voice for speech.  Changing the voice put the
language back to U.S. English, reported on Ubuntu MATE, Trisquel, Debian
and Accessible-Coconut.

Each listed name now carries its language, "Benjamin [es-MX]", so no two
languages share a name.  The plain name still chooses its voice, for
settings saved before.  The voice never changes the language: Orca sets
the language itself, before the voice (speechdispatcherfactory.py,
_set_family).

Voices are told apart by their pitch, which is what a voice changes, and
the language by the length of a message, which is what the language's
phonemes change.  Two renders of the same text are never the same sample
for sample.

Linux only: needs build/sd_tgsb (make -f Makefile.linux) and espeak-ng.
The naming rules are tested on every platform in
tests/cpp/test_sd_voice_names.cpp.
"""
from __future__ import annotations

import pathlib
import re
import sys

import pytest

from _sd_module import SdModule

REPO = pathlib.Path(__file__).resolve().parents[1]
MODULE = REPO / "build" / "sd_tgsb"

pytestmark = pytest.mark.skipif(
    not sys.platform.startswith("linux") or not MODULE.is_file(),
    reason="needs Linux and build/sd_tgsb (make -f Makefile.linux)")

SPANISH = "<speak>Hola, buenos días. ¿Cómo estás hoy?</speak>"


@pytest.fixture
def sd(tmp_path):
    with SdModule(MODULE, REPO, tmp_path) as module:
        yield module


@pytest.fixture
def voices(sd):
    listed = sd.list_voices()
    assert len(listed) > 50, "the voice list is short: has the module changed?"
    return listed


def _orca_families(voices):
    """What Orca 42 to 50 makes of the list (speechdispatcherfactory.py,
    getVoiceFamilies): name, language, dialect."""
    return [{"name": n, "lang": l.partition("-")[0], "dialect": l.partition("-")[2]} for n, l, _ in voices]


def _orca_find(families, name):
    """Orca's lookup of a saved voice: the first family with that name."""
    return next(f for f in families if f["name"] == name)


def test_no_two_listed_voices_share_a_name(voices):
    names = [n for n, _, _ in voices]
    shared = sorted({n for n in names if names.count(n) > 1})
    assert not shared, f"names listed more than once: {shared[:5]}"


def test_each_name_carries_the_language_it_is_listed_under(voices):
    for name, lang, _ in voices:
        assert name.endswith(f" [{lang}]"), (name, lang)


def test_the_region_is_written_as_orca_writes_it(voices):
    for _, lang, _ in voices:
        assert re.fullmatch(r"[a-z]{2,3}(-[A-Z]{2})?", lang), lang


def test_orca_finds_the_spanish_voice_when_it_looks_up_the_spanish_name(voices):
    """The reported case: Benjamin chosen with Spanish (Mexico)."""
    families = _orca_families(voices)
    found = _orca_find(families, "Benjamin [es-MX]")
    assert (found["lang"], found["dialect"]) == ("es", "MX")
    # And every voice in every language comes back as itself.
    for f in families:
        assert _orca_find(families, f["name"]) == f


def test_profiles_are_listed_per_language_too(voices):
    profiles = [n for n, _, _ in voices if "(profile)" in n]
    assert profiles, "no profile voices listed"
    assert any(n.startswith("Beth (profile) [") for n in profiles)


def test_the_listed_name_and_the_plain_name_are_the_same_voice(sd):
    """Settings saved before this hold the plain name."""
    sd.set(language="es-MX", synthesis_voice="David [es-MX]")
    listed = sd.message("SPEAK", SPANISH)
    sd.set(language="es-MX", synthesis_voice="David")
    plain = sd.message("SPEAK", SPANISH)
    sd.set(language="es-MX", synthesis_voice="Adam [es-MX]")
    adam = sd.message("SPEAK", SPANISH)
    assert listed.samples == plain.samples
    f_listed, f_plain, f_adam = listed.f0_median(), plain.f0_median(), adam.f0_median()
    assert f_adam > 60
    assert f_listed == pytest.approx(f_plain, rel=0.05)
    # David's pitch is three quarters of Adam's: the voice did change.
    assert f_listed < f_adam * 0.88, (f_listed, f_adam)


def test_choosing_a_voice_does_not_change_the_language(sd):
    """Orca sets the language and then the voice.  A voice whose listed
    language is another one still speaks the language that was set."""
    sd.set(language="es-MX", synthesis_voice="Benjamin [es-MX]")
    spanish = sd.message("SPEAK", SPANISH)
    sd.set(language="es-MX", synthesis_voice="Benjamin [en-US]")
    still_spanish = sd.message("SPEAK", SPANISH)
    sd.set(language="en-US", synthesis_voice="Benjamin [en-US]")
    english = sd.message("SPEAK", SPANISH)
    assert spanish.samples > 8000
    assert english.samples != spanish.samples, "the two languages read the text alike: this shows nothing"
    assert still_spanish.samples == spanish.samples


def test_a_profile_by_its_listed_name_its_old_name_and_its_bare_name(sd):
    sd.set(language="hu", synthesis_voice="Beth (profile) [hu]")
    a = sd.message("SPEAK", "<speak>Jó napot kívánok.</speak>")
    sd.set(language="hu", synthesis_voice="Beth (profile)")
    b = sd.message("SPEAK", "<speak>Jó napot kívánok.</speak>")
    sd.set(language="hu", synthesis_voice="Beth")
    c = sd.message("SPEAK", "<speak>Jó napot kívánok.</speak>")
    assert a.samples > 4000
    assert a.samples == b.samples == c.samples
    assert a.f0_median() == pytest.approx(b.f0_median(), rel=0.05)
