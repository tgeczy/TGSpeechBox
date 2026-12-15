/*
 * VoiceSettings — The settings each voice has of its own.
 *
 * One place for how they are stored ("adv_<key>.<voice>") and what each one
 * is until it is set, so that opening the app, choosing a voice and
 * resetting one agree.  The TTS service reads the same keys with the same
 * defaults (TgsbTtsService.applyAdvancedSettings).
 *
 * License: GPL-3.0
 */

package com.tgspeechbox.tts

import android.content.SharedPreferences

internal class VoiceSettings(private val prefs: SharedPreferences) {

    fun slider(voiceId: String, key: String): Float {
        val default = default(voiceId, key)
        val stored = storedKey(voiceId, key) ?: return default
        return prefs.getFloat(stored, default)
    }

    fun setSlider(voiceId: String, key: String, value: Float) {
        prefs.edit().putFloat(voiceKey(voiceId, key), value).apply()
    }

    fun pitchMode(voiceId: String): String {
        val stored = storedKey(voiceId, PITCH_MODE) ?: return DEFAULT_PITCH_MODE
        return prefs.getString(stored, DEFAULT_PITCH_MODE) ?: DEFAULT_PITCH_MODE
    }

    fun setPitchMode(voiceId: String, mode: String) {
        prefs.edit().putString(voiceKey(voiceId, PITCH_MODE), mode).apply()
    }

    /** Put these voices back to their defaults.  Written out rather than
     *  removed: a removed one would fall back to the old shared value. */
    fun reset(voiceIds: List<String>) {
        val edit = prefs.edit()
        for (voiceId in voiceIds) {
            for (key in SLIDER_DEFAULTS.keys) edit.putFloat(voiceKey(voiceId, key), default(voiceId, key))
            edit.putString(voiceKey(voiceId, PITCH_MODE), DEFAULT_PITCH_MODE)
        }
        edit.apply()
    }

    /** The voice's own value, else the one all voices shared before each had its own. */
    private fun storedKey(voiceId: String, key: String): String? =
        listOf(voiceKey(voiceId, key), PREFIX + key).firstOrNull { prefs.contains(it) }

    private fun voiceKey(voiceId: String, key: String) = "$PREFIX$key.$voiceId"

    private fun default(voiceId: String, key: String): Float =
        if (key == "headSize" && voiceId == "david") 100f   // David's preset is the larger head
        else SLIDER_DEFAULTS.getValue(key)

    companion object {
        private const val PREFIX = "adv_"
        private const val PITCH_MODE = "pitchMode"
        private const val DEFAULT_PITCH_MODE = "espeak_style"

        /** Every per-voice slider (0–100) and its default. */
        val SLIDER_DEFAULTS = mapOf(
            // VoicingTone
            "voiceTilt" to 50f, "noiseGlottalMod" to 0f, "pitchSyncF1" to 50f, "pitchSyncB1" to 50f,
            "speedQuotient" to 50f, "aspirationTilt" to 50f, "cascadeBwScale" to 50f,
            "voiceTremor" to 0f, "headSize" to 50f, "chorusDepth" to 0f, "chorusDetune" to 33f,
            // FrameEx
            "creakiness" to 0f, "breathiness" to 0f, "jitter" to 0f, "shimmer" to 0f,
            "glottalSharpness" to 50f,
            // Pitch
            "inflectionScale" to 58f, "inflection" to 50f,
        )
    }
}
