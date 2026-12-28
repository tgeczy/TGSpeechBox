"""Spanish capitals and "tw" read as Eloquence and OneCore read them (#146).

Greg: "descargar WinRAR para PC" spelled out "r a r", and so did "el hombre
MAS fuerte", "es UN color", "navegando por la WEB"; "Shania Twain" came out
"T wain", and "twa, twe, twi, two, twu" letter by letter.  eSpeak NG's
Spanish spells most short all-caps words while it reads others ("ONU",
"NASA") as words, and has no reading for "tw".

For languages that ask (es.yaml), the text preparation every platform runs
before eSpeak now reads an all-caps word as a word when Spanish could
pronounce it, and leaves it to be spelled when it couldn't ("PC", "DNI",
"BBC", "ONG"); Roman numerals are left alone.  "tw" before a vowel is read
"tu" (Twain -> Tuain).

Run through the driver's own path: prepareText, then NVDA's eSpeak.
"""
from __future__ import annotations

import pytest

# Letter names eSpeak says when it spells: erre, eme, ese, uve doble, ene, be...
SPELLED = ("ˌere", "ˌeme", "ˌese", "ðˌoβle", "ˌene", "ˌuβe", "ˌeˌu")


def _ipa(driver, text):
    return driver._espeakTextToIPA(driver._frontend.prepareText(text))


@pytest.mark.parametrize("text,word", [
    ("descargar WinRAR para PC", "rˈaɾ"),
    ("el hombre MAS fuerte", "mˈas"),
    ("es UN color", "ˈun"),
    ("navegando por la WEB", "wˈeb"),
    ("Shania Twain", "twˈa"),
    ("twa twe twi two twu", "twˈa"),
    ("la NASA", "nˈasa"),
])
def test_pronounceable_words_are_read_as_words(harness, text, word):
    harness.driver.language = "es"
    ipa = _ipa(harness.driver, text)
    assert word in ipa.replace("ˌ", "ˈ") or word in ipa, f"{text!r} -> {ipa}"
    assert not any(s in ipa for s in ("ðˌoβle", "ˌereˌa", "ˌemeˌa", "ˌuˈɛne")), f"{text!r} still spelled: {ipa}"


@pytest.mark.parametrize("text", ["PC", "DNI", "BBC", "ONG", "ADN", "TV"])
def test_unpronounceable_ones_are_still_spelled(harness, text):
    harness.driver.language = "es"
    assert harness.driver._frontend.prepareText(text) == text


@pytest.mark.parametrize("text", ["Carlos III", "el siglo XXI", "Juan Pablo II", "IV"])
def test_roman_numerals_are_left_alone(harness, text):
    harness.driver.language = "es"
    assert harness.driver._frontend.prepareText(text) == text


def test_only_where_the_pack_asks(harness):
    harness.driver.language = "en-us"
    assert harness.driver._frontend.prepareText("the WEB and Twain") == "the WEB and Twain"


# #231: the rewrites above reached words eSpeak NG already says right.  "tw"
# was "tu" anywhere in a word, so "software" went to eSpeak as "softuare"
# and was read "softwáre"; "ETI" was lowercased to "eti".  3.01 read both as
# eSpeak NG's Spanish dictionary does (dictsource/es_list: "software
# s'oftwer", "ETI itj'aI").

@pytest.mark.parametrize("lang", ["es", "es-mx"])
@pytest.mark.parametrize("text,word", [
    ("software", "sˈoftweɾ"),
    ("el software libre", "sˈoftweɾ"),
    ("SOFTWARE", "sˈoftweɾ"),
    ("network", "netwˈoɾk"),
    ("ETI", "itjˈa"),
    ("la ETI de", "itjˈa"),
])
def test_words_espeak_reads_are_read_as_it_reads_them(harness, lang, text, word):
    harness.driver.language = lang
    ipa = _ipa(harness.driver, text)
    assert word in ipa, f"{text!r} -> {ipa}"
    assert "wˈaɾe" not in ipa and "ˈeti" not in ipa, f"{text!r} -> {ipa}"


@pytest.mark.parametrize("lang", ["es", "es-mx"])
def test_twain_is_still_tuain(harness, lang):
    harness.driver.language = lang
    ipa = _ipa(harness.driver, "Shania Twain")
    assert "twˈa" in ipa and "tˈewˈ" not in ipa, ipa


# #233: the letter r is named "erre", as the Real Academia Española names it
# ("Ortografía de la lengua española", 2010; "ere" is advised against,
# https://www.rae.es/dpd/r), and as Greg and Dani, native speakers, say it.
# "ere" (#122) had stood in while the trill was not right yet.

@pytest.mark.parametrize("lang", ["es", "es-mx"])
def test_the_letter_r_is_erre_and_words_keep_their_r(harness, lang):
    harness.driver.language = lang
    d = harness.driver
    for letter in ("r", "R", "r?"):
        ipa = _ipa(d, letter)
        assert "er" in ipa and "ɾ" not in ipa, f"{letter!r} -> {ipa}"
    # The name is only for the letter on its own: the tap and the trill
    # still tell these two words apart.
    assert "ɾ" in _ipa(d, "pero") and "ɾ" not in _ipa(d, "perro")
    for word in ("pero", "perro", "caro", "carro", "r a r", "rrr"):
        assert d._frontend.prepareText(word) == word
