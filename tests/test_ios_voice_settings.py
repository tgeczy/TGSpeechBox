"""The iOS/macOS Speak tab speaks with the settings of the voice it names.

Each voice has sliders and a pitch mode of its own, stored as
"adv_<key>.<voice>".  The system voice (TGSBAudioUnit.swift) reads them for
the voice it speaks with.  The Speak tab's preview took that voice's sound
but the sliders of the voice last *edited* on the Engine Settings tab, and
its pitch mode from the old shared "adv_pitchMode", which nothing has
written since each voice got its own, so the preview ignored the choice.
And a reset gave David a head size of 50, where his default is 100, for
VoiceOver too.

Held from the source: no test in this repository compiles the Swift.
"""
from __future__ import annotations

import pathlib
import re

IOS = pathlib.Path(__file__).resolve().parents[1] / "src" / "platforms" / "ios"
ENGINE = (IOS / "host-app" / "TgsbEngine.swift").read_text(encoding="utf-8")
SETTINGS = (IOS / "host-app" / "EngineSettingsView.swift").read_text(encoding="utf-8")
SYSTEM_VOICE = (IOS / "au-extension" / "TGSBAudioUnit.swift").read_text(encoding="utf-8")


def _function(source: str, start: str) -> str:
    """The function from its first line to the next one at its indentation."""
    i = source.index(start)
    return source[i:source.index("\n    }\n", i)]


PREVIEW = _function(ENGINE, "    func applyEngineSettings() {")
SYSTEM = _function(SYSTEM_VOICE, "    private func applyEngineSettings(_ eng: OpaquePointer, voice: String) {")
RESET = _function(SETTINGS, "    private func resetToDefaults() {")


def _pitch_mode(body: str) -> str:
    """The statement that chooses the pitch mode, on one line."""
    return re.sub(r"\s+", " ", re.search(r'let mode = .*?"espeak_style"', body, re.S).group(0))


def test_the_preview_uses_the_settings_of_the_voice_it_speaks_with():
    assert "let voice = selectedVoice.id\n" in PREVIEW
    assert "adv_selectedVoice" not in ENGINE, "that is the voice being edited, not the one speaking"


def test_the_voice_ids_are_the_names_the_settings_are_stored_under():
    """Lowercase on both sides, or a voice would never find its settings."""
    assert 'Text(name).tag(name.lowercased())' in SETTINGS
    assert 'id: n.lowercased()' in ENGINE
    presets = re.findall(r'PRESET\("(\w+)"', (IOS / "bridge" / "tgsb_bridge.cpp").read_text(encoding="utf-8"))
    assert len(presets) == 5 and all(p == p.lower() for p in presets)


def test_the_preview_reads_the_pitch_mode_as_the_system_voice_does():
    assert _pitch_mode(PREVIEW) == _pitch_mode(SYSTEM)
    assert 'adv_pitchMode.\\(voice)' in _pitch_mode(PREVIEW)


def test_the_preview_and_the_system_voice_have_the_same_defaults():
    def sliders(body):
        return dict(re.findall(r'load\("(\w+)", ([^)]+)\)', body))
    assert len(sliders(SYSTEM)) == 18
    assert sliders(PREVIEW) == sliders(SYSTEM)


def test_reset_gives_every_voice_its_own_default():
    defaults = dict(re.findall(r'load\("(\w+)", ([^)]+)\)', SYSTEM))
    written = {key: value for value, key in
               re.findall(r'd\?\.set\(([^,]+),\s+forKey: "adv_(\w+)\.\\\(v\)"\)', RESET) if key != "pitchMode"}
    assert written.keys() == defaults.keys()
    for key, default in defaults.items():
        if key == "headSize":
            assert written[key] == 'v == "david" ? 100.0 : 50.0'
        else:
            assert float(written[key]) == float(default), key


def test_reset_shows_davids_own_head_size():
    assert 'headSize = selectedVoice == "david" ? 100 : 50\n' in RESET
