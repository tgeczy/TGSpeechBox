"""Android's "engine settings" opens the TGSpeechBox app on its Engine Settings tab.

There were two settings screens: the app, and a smaller one that only
Android's text-to-speech settings opened, with the voice and the languages
the app already has.  Now the engine names an alias of the app's own
activity, and the app, seeing it was opened by that name, shows the tab.

The app reads its settings when it starts, so there must be one copy of it:
opened from Android's settings in the default launch mode it would start a
second one beside an app already open, and each would show and save its own
idea of the settings.  singleTask brings the open one forward instead.

Read from the sources, so it runs without the Android tools.
"""
from __future__ import annotations

import pathlib
import xml.etree.ElementTree as ET

MAIN = pathlib.Path(__file__).resolve().parents[1] / "src" / "platforms" / "android" / "app" / "src" / "main"
NS = "{http://schemas.android.com/apk/res/android}"
PACKAGE = "com.tgspeechbox.tts"


def _activities() -> dict[str, ET.Element]:
    """The manifest's activities by full class name."""
    root = ET.parse(MAIN / "AndroidManifest.xml").getroot()
    found = {}
    for activity in root.iter("activity"):
        name = activity.get(NS + "name")
        found[PACKAGE + name if name.startswith(".") else name] = activity
    return found


def _settings_entry() -> ET.Element:
    """The manifest entry Android's settings open: the one tts_engine.xml names."""
    wanted = ET.parse(MAIN / "res" / "xml" / "tts_engine.xml").getroot().get(NS + "settingsActivity")
    root = ET.parse(MAIN / "AndroidManifest.xml").getroot()
    entries = [a for a in root.iter("activity-alias") if PACKAGE + a.get(NS + "name") == wanted]
    assert len(entries) == 1, f"{wanted} is not an alias in the manifest"
    return entries[0]


def _launcher() -> str:
    launchers = [name for name, activity in _activities().items()
                 if any(c.get(NS + "name") == "android.intent.category.LAUNCHER" for c in activity.iter("category"))]
    assert len(launchers) == 1, launchers
    return launchers[0]


def test_engine_settings_open_the_app():
    assert PACKAGE + _settings_entry().get(NS + "targetActivity") == _launcher()


def test_android_settings_may_open_it():
    """Another app starts it, so it must be exported."""
    assert _settings_entry().get(NS + "exported") == "true"


def test_it_is_not_a_second_icon_in_the_app_list():
    assert not list(_settings_entry().iter("intent-filter"))


def test_the_app_knows_the_entry_by_its_name():
    """The name is written in the manifest and in MainActivity; apart, the app
    would open on the Speak tab without a word."""
    source = (MAIN / "kotlin" / pathlib.Path(*_launcher().split("."))).with_suffix(".kt").read_text(encoding="utf-8")
    assert f'"{PACKAGE + _settings_entry().get(NS + "name")}"' in source


def test_there_is_one_copy_of_the_app():
    assert _activities()[_launcher()].get(NS + "launchMode") == "singleTask"


def test_every_activity_in_the_manifest_has_its_class():
    for name in _activities():
        source = MAIN / "kotlin" / pathlib.Path(*name.split(".")).with_suffix(".kt")
        assert source.is_file(), name
