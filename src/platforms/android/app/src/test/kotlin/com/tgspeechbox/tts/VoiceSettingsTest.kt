package com.tgspeechbox.tts

import android.content.SharedPreferences
import org.junit.Assert.assertEquals
import org.junit.Test
import java.lang.reflect.Proxy

/**
 * The settings each voice has of its own: where they are stored, what they
 * are until set, and what a reset puts back.
 *
 * Run: gradlew :app:testReleaseUnitTest
 */
class VoiceSettingsTest {
    private val stored = HashMap<String, Any?>()
    private val settings = VoiceSettings(fakePrefs())

    /** SharedPreferences over a map; only what VoiceSettings calls. */
    private fun fakePrefs(): SharedPreferences {
        lateinit var editor: SharedPreferences.Editor
        editor = fake { name, args ->
            if (name.startsWith("put")) { stored[args[0] as String] = args[1]; editor }
            else if (name == "apply") null
            else error(name)
        }
        return fake { name, args ->
            when (name) {
                "contains" -> stored.containsKey(args[0])
                "getFloat", "getString" -> stored.getOrDefault(args[0] as String, args[1])
                "edit" -> editor
                else -> error(name)
            }
        }
    }

    private inline fun <reified T> fake(crossinline answer: (String, Array<out Any?>) -> Any?): T =
        Proxy.newProxyInstance(T::class.java.classLoader, arrayOf(T::class.java)) { _, method, args ->
            answer(method.name, args ?: emptyArray())
        } as T

    @Test
    fun unsetSlidersAreTheDefaults() {
        assertEquals(50f, settings.slider("adam", "voiceTilt"), 0f)
        assertEquals(33f, settings.slider("robert", "chorusDetune"), 0f)
        assertEquals("espeak_style", settings.pitchMode("adam"))
    }

    @Test
    fun davidsHeadIsLarger() {
        assertEquals(100f, settings.slider("david", "headSize"), 0f)
        assertEquals(50f, settings.slider("adam", "headSize"), 0f)
    }

    @Test
    fun aVoicesSettingIsItsOwn() {
        settings.setSlider("adam", "voiceTilt", 20f)
        settings.setPitchMode("adam", "klatt_style")
        assertEquals(20f, settings.slider("adam", "voiceTilt"), 0f)
        assertEquals(50f, settings.slider("robert", "voiceTilt"), 0f)
        assertEquals("espeak_style", settings.pitchMode("robert"))
        assertEquals("stored where the TTS service reads it", 20f, stored["adv_voiceTilt.adam"])
    }

    @Test
    fun theOldSharedValueStandsInUntilAVoiceHasItsOwn() {
        stored["adv_voiceTilt"] = 70f
        assertEquals(70f, settings.slider("adam", "voiceTilt"), 0f)
        settings.setSlider("adam", "voiceTilt", 20f)
        assertEquals(20f, settings.slider("adam", "voiceTilt"), 0f)
    }

    @Test
    fun resetPutsBackEveryDefaultOfTheVoicesNamedAndNoOthers() {
        for (voice in listOf("david", "robert")) {
            for (key in VoiceSettings.SLIDER_DEFAULTS.keys) settings.setSlider(voice, key, 77f)
            settings.setPitchMode(voice, "legacy")
        }
        stored["adv_voiceTilt"] = 70f   // the old shared value must not come back
        settings.reset(listOf("david"))
        for ((key, default) in VoiceSettings.SLIDER_DEFAULTS) {
            assertEquals(key, if (key == "headSize") 100f else default, settings.slider("david", key), 0f)
            assertEquals(key, 77f, settings.slider("robert", key), 0f)
        }
        assertEquals("espeak_style", settings.pitchMode("david"))
        assertEquals("legacy", settings.pitchMode("robert"))
    }
}
