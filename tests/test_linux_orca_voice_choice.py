"""Orca's own voice code against the built module (#229).

The reporter chose Benjamin in Spanish (Mexico), changed the voice in
Orca's Preferences, pressed Apply, and Orca was speaking U.S. English.

These run Orca's real code, not a copy of it: the voice list
(speechdispatcherfactory.SpeechServer.getVoiceFamilies), the Preferences
dialog opening on the saved voice (orca_gui_prefs.OrcaSetupGUI:
_setupVoices, _setSpeechFamiliesChoice, _setupFamilies), the user picking
another voice (speechFamiliesChanged) and the voice being applied
(SpeechServer._set_family).  Only GTK's widgets and the connection to
speech-dispatcher are stand-ins: the stand-in connection passes Orca's
commands to build/sd_tgsb, which speaks.

What Orca did, in Orca 42: on opening, Preferences finds the saved voice by
its name and sets the language box from the first voice with that name.
Every language listed "Benjamin", U.S. English first, so the language box
showed U.S. English, the voices offered were the English ones, and the voice
picked from them was saved with U.S. English.  Orca 51 finds a voice by its
name the same way (speech_manager.set_voice_by_name).

TGSB_SD_MODULE names another module binary, to show the fault on a module
built before the fix.  Linux only; needs Orca (tested with 42) and
build/sd_tgsb.
"""
from __future__ import annotations

import os
import pathlib
import sys

import pytest

from _sd_module import SdModule

REPO = pathlib.Path(__file__).resolve().parents[1]
MODULE = pathlib.Path(os.environ.get("TGSB_SD_MODULE", REPO / "build" / "sd_tgsb"))

pytestmark = pytest.mark.skipif(
    not sys.platform.startswith("linux") or not MODULE.is_file(),
    reason="needs Linux and build/sd_tgsb (make -f Makefile.linux)")

orca_prefs = pytest.importorskip("orca.orca_gui_prefs", reason="needs Orca installed")
from orca import acss, guilabels, speechserver  # noqa: E402
from orca import speechdispatcherfactory as sdf  # noqa: E402

VF = speechserver.VoiceFamily
DEFAULT = 0   # orca_gui_prefs: the "Default" voice type
SPANISH = "<speak>Hola, buenos días. ¿Cómo estás hoy?</speak>"


class _Client:
    """speechd's client, as far as Orca uses it here: each call is passed to
    the module as speech-dispatcher would pass it."""

    def __init__(self, sd):
        self.sd = sd

    def list_synthesis_voices(self):
        # A tuple, as speechd's client returns it: Orca adds it to a tuple,
        # and drops the whole list without a word if it is anything else.
        return tuple(self.sd.list_voices())

    def set_language(self, lang):
        self.sd.set(language=lang)

    def set_synthesis_voice(self, name):
        self.sd.set(synthesis_voice=name)


class _Server:
    """A SpeechServer with Orca's methods and a stand-in connection."""
    getVoiceFamilies = sdf.SpeechServer.getVoiceFamilies
    _set_family = sdf.SpeechServer._set_family
    _get_language_and_dialect = sdf.SpeechServer._get_language_and_dialect

    def __init__(self, sd):
        self._client = _Client(sd)
        self._default_voice_name = guilabels.SPEECH_DEFAULT_VOICE % "tgsb"

    def _send_command(self, command, *args, **kw):
        return command(*args, **kw)


class _Widget:
    def __init__(self):
        self.active = -1

    def set_active(self, i):
        self.active = i

    def get_active(self):
        return self.active


class _Model:
    def clear(self):
        pass

    def append(self, row):
        pass


class _Prefs:
    """Orca's Preferences dialog, its methods Orca's own; GTK stood in for."""
    _setupVoices = orca_prefs.OrcaSetupGUI._setupVoices
    _setupFamilies = orca_prefs.OrcaSetupGUI._setupFamilies
    _setSpeechFamiliesChoice = orca_prefs.OrcaSetupGUI._setSpeechFamiliesChoice
    speechFamiliesChanged = orca_prefs.OrcaSetupGUI.speechFamiliesChanged
    _setFamilyNameForVoiceType = orca_prefs.OrcaSetupGUI._setFamilyNameForVoiceType

    def __init__(self, server, saved_family):
        self.speechServersChoice = server
        self.voice = {acss.ACSS.FAMILY: saved_family}
        self.widgets = {}
        self.speechLanguagesModel = _Model()
        self.speechFamiliesModel = _Model()
        self.selectedLanguageChoices = {}
        self.selectedFamilyChoices = {}
        self.speechLanguagesChoice = None
        self.speechFamiliesChoice = None
        self.speechFamiliesChoices = []

    def get_widget(self, name):
        return self.widgets.setdefault(name, _Widget())

    def populateComboBox(self, combo, items):
        pass

    def _setVoiceSettingsForVoiceType(self, voice_type):
        pass

    def _getKeyValueForVoiceType(self, voice_type, key, use_default=True):
        return self.voice.get(key)

    def _getACSSForVoiceType(self, voice_type):
        return self.voice

    def open(self):
        """The dialog opening on the saved voice, as Orca 42 does it."""
        self.initializingSpeech = True
        self._setupVoices()
        self._setSpeechFamiliesChoice(self.voice[acss.ACSS.FAMILY][VF.NAME])
        self.initializingSpeech = False

    def pick_voice(self, base_name):
        """The user choosing a voice in the Person box, among those offered
        for the language the box shows."""
        names = [f[VF.NAME] for f in self.speechFamiliesChoices]
        index = next(i for i, n in enumerate(names) if n.split(" [")[0] == base_name)
        widget = self.get_widget("speechFamilies")
        widget.set_active(index)
        self.speechFamiliesChanged(widget)


@pytest.fixture
def sd(tmp_path):
    with SdModule(MODULE, REPO, tmp_path) as module:
        yield module


def _saved(server, base_name, lang, dialect):
    """The voice as Orca saves it when chosen in Preferences: the listed
    family for that name and language."""
    for f in server.getVoiceFamilies():
        if f[VF.NAME].split(" [")[0] == base_name and (f[VF.LANG], f[VF.DIALECT]) == (lang, dialect):
            return dict(f)
    raise AssertionError(f"{base_name} is not listed in {lang}-{dialect}")


def _speak_with(server, family):
    server._set_family(family)
    return server._client.sd.message("SPEAK", SPANISH)


def test_preferences_opens_on_the_saved_language(sd):
    server = _Server(sd)
    prefs = _Prefs(server, _saved(server, "Benjamin", "es", "MX"))
    prefs.open()
    assert prefs.speechLanguagesChoice == "es-MX"
    assert prefs.speechFamiliesChoice[VF.NAME].startswith("Benjamin")


def test_changing_the_voice_in_preferences_keeps_the_language(sd):
    """The report, step by step."""
    server = _Server(sd)
    prefs = _Prefs(server, _saved(server, "Benjamin", "es", "MX"))
    prefs.open()
    prefs.pick_voice("David")
    family = prefs.voice[acss.ACSS.FAMILY]
    assert family[VF.NAME].startswith("David")
    assert (family[VF.LANG], family[VF.DIALECT]) == ("es", "MX")

    # Applied, it speaks Spanish (Mexico) in David's voice.
    applied = _speak_with(server, family)
    sd.set(language="es-MX", synthesis_voice="David")
    reference = sd.message("SPEAK", SPANISH)
    assert applied.samples == reference.samples
    assert applied.f0_median() == pytest.approx(reference.f0_median(), rel=0.05)


def test_the_language_holds_over_repeated_visits(sd):
    server = _Server(sd)
    family = _saved(server, "Benjamin", "es", "MX")
    for voice in ("David", "Adam", "Benjamin", "Caleb"):
        prefs = _Prefs(server, family)
        prefs.open()
        prefs.pick_voice(voice)
        family = dict(prefs.voice[acss.ACSS.FAMILY])
        assert (family[VF.LANG], family[VF.DIALECT]) == ("es", "MX"), voice


def test_a_voice_saved_before_the_fix_is_chosen_again_once_and_then_holds(sd):
    """Settings saved by an older module hold the plain name, "Benjamin",
    which the list no longer has.  Preferences then falls back to its first
    language; the user chooses Spanish (Mexico) and the voice once, and from
    then on it holds.  The module still speaks the plain name as Benjamin,
    so speech is right until then (tests/test_linux_speechd_voices.py)."""
    server = _Server(sd)
    prefs = _Prefs(server, {VF.NAME: "Benjamin", VF.LANG: "es", VF.DIALECT: "MX", VF.VARIANT: None})
    prefs.open()
    # The user chooses the language, then the voice.
    lang_widget = prefs.get_widget("speechLanguages")
    prefs.speechLanguagesChoice = "es-MX"
    lang_widget.set_active(prefs.speechLanguagesChoices.index("es-MX"))
    prefs._setupFamilies()
    prefs.pick_voice("Benjamin")
    family = dict(prefs.voice[acss.ACSS.FAMILY])
    assert (family[VF.LANG], family[VF.DIALECT]) == ("es", "MX")

    again = _Prefs(server, family)
    again.open()
    assert again.speechLanguagesChoice == "es-MX"
