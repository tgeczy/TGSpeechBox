package com.tgspeechbox.tts

import android.app.Application
import android.content.SharedPreferences
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

/**
 * The app has two voice choices: the voice TalkBack and the Speak tab use
 * ("Voice"), and the one whose sliders the Engine Settings tab shows
 * ("Editing Voice").  They shared one value, so choosing Robert to edit made
 * the Speak tab say "Voice: Robert" while TalkBack went on with Adam.
 *
 * Runs in the installed app with its real settings, which are put back.
 */
@RunWith(AndroidJUnit4::class)
class VoiceChoiceTest {
    private val app = InstrumentationRegistry.getInstrumentation().targetContext.applicationContext as Application
    private val prefs: SharedPreferences = TgsbStorage.prefs(app)
    private lateinit var before: Map<String, *>

    private val ids = TgsbTtsService.VOICES.map { it.id }
    private val adam = ids.indexOf("adam")
    private val robert = ids.indexOf("robert")
    private val david = ids.indexOf("david")

    @Before
    fun setUp() {
        before = HashMap(prefs.all)
        prefs.edit().clear().commit()
    }

    @After
    fun putTheSettingsBack() {
        val edit = prefs.edit().clear()
        for ((key, value) in before) {
            when (value) {
                is String -> edit.putString(key, value)
                is Float -> edit.putFloat(key, value)
                is Int -> edit.putInt(key, value)
                is Long -> edit.putLong(key, value)
                is Boolean -> edit.putBoolean(key, value)
                is Set<*> -> edit.putStringSet(key, value.map { it as String }.toSet())
            }
        }
        edit.commit()
    }

    /** The app's state as it opens, used on the main thread as the app does. */
    private fun opened(use: (TgsbViewModel) -> Unit) =
        InstrumentationRegistry.getInstrumentation().runOnMainSync { use(TgsbViewModel(app)) }

    private fun savedVoice() = prefs.getString(TgsbTtsService.PREF_VOICE_PRESET, TgsbTtsService.DEFAULT_PRESET)

    @Test
    fun editingAVoiceDoesNotChangeTheVoiceInUse() = opened { vm ->
        vm.onEditingVoiceSelected(robert)
        assertEquals("the voice shown", adam, vm.selectedVoiceIndex.value)
        assertEquals("the voice TalkBack uses", "adam", savedVoice())
    }

    @Test
    fun theSpeakTabSpeaksWithItsOwnVoicesSliders() = opened { vm ->
        vm.onVoiceTiltChanged(30f)
        vm.onEditingVoiceSelected(robert)
        vm.onVoiceTiltChanged(90f)
        assertEquals("the slider on the screen is Robert's", 90f, vm.voiceTilt.value, 0f)
        assertEquals("the preview speaks as Adam is set", 30f, vm.inUse("voiceTilt"), 0f)
    }

    @Test
    fun choosingAVoiceIsSavedAndShowsItsSliders() = opened { vm ->
        vm.onEditingVoiceSelected(robert)
        vm.onVoiceTiltChanged(90f)
        vm.onEditingVoiceSelected(adam)
        vm.onVoiceSelected(robert)
        assertEquals("robert", savedVoice())
        assertEquals(robert, vm.editingVoiceIndex.value)
        assertEquals(90f, vm.voiceTilt.value, 0f)
    }

    @Test
    fun theAppOpensWithTheSavedVoicesOwnSliders() {
        prefs.edit().putString(TgsbTtsService.PREF_VOICE_PRESET, "robert")
            .putFloat("adv_voiceTilt.robert", 70f).putFloat("adv_voiceTilt.adam", 20f).commit()
        opened { vm ->
            assertEquals(robert, vm.selectedVoiceIndex.value)
            assertEquals(70f, vm.voiceTilt.value, 0f)
        }
    }

    @Test
    fun resetGivesDavidHisOwnHeadSize() = opened { vm ->
        vm.onVoiceSelected(david)
        assertEquals("before anything is set", 100f, vm.headSize.value, 0f)
        vm.onHeadSizeChanged(10f)
        vm.resetToDefaults()
        assertEquals("after reset", 100f, vm.headSize.value, 0f)
        vm.onHeadSizeChanged(10f)
        vm.resetToDefaults(allVoices = true)
        assertEquals("after resetting all", 100f, vm.headSize.value, 0f)
    }
}
