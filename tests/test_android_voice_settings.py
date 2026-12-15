"""The Android app and its TTS service agree on each voice's settings.

The app writes them (VoiceSettings.kt) and the service reads them
(TgsbTtsService.kt), each with its own list of what a slider is until it is
set.  Apart, the app would show one value while TalkBack spoke with another.

Read from the sources, so it runs without the Android tools.
"""
from __future__ import annotations

import pathlib
import re

TTS = (pathlib.Path(__file__).resolve().parents[1]
       / "src/platforms/android/app/src/main/kotlin/com/tgspeechbox/tts")


def _read(name: str) -> str:
    return (TTS / name).read_text(encoding="utf-8")


def test_app_and_service_have_the_same_sliders_and_defaults():
    app = {k: float(v) for k, v in re.findall(r'"(\w+)" to ([\d.]+)f', _read("VoiceSettings.kt"))}
    service = {k: float(v) for k, v in
               re.findall(r'prefFloat\("(\w+)", (?:if \(voice == "david"\) 100f else )?([\d.]+)f, voice\)',
                          _read("TgsbTtsService.kt"))}
    assert len(app) == 18
    assert app == service


def test_both_know_davids_larger_head():
    assert 'prefFloat("headSize", if (voice == "david") 100f' in _read("TgsbTtsService.kt")
    assert re.search(r'key == "headSize" && voiceId == "david"\) 100f', _read("VoiceSettings.kt"))


def test_both_tabs_draw_the_same_voice_box():
    """One box, one value: the two tabs cannot show different voices."""
    for tab in ("SpeakScreen.kt", "AdvancedScreen.kt"):
        assert _read(tab).count("VoicePicker(viewModel)") == 1, tab
        assert "DropdownMenu(" not in _read(tab), f"{tab} draws a dropdown of its own"
