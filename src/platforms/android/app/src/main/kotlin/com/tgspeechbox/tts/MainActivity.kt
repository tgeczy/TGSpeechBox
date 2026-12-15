/*
 * MainActivity — Launcher activity for TGSpeechBox.
 *
 * Consumer-facing UI with a Speak tab and an Advanced settings tab.
 * Uses TgsbSpeakEngine (direct JNI) for speech playback, completely
 * independent of the TextToSpeechService used by TalkBack.
 *
 * Android's "engine settings" opens it too, by the name EngineSettings (an
 * alias in the manifest), and then it shows the Engine Settings tab.
 *
 * License: GPL-3.0
 */

package com.tgspeechbox.tts

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.lifecycle.ViewModelProvider
import kotlinx.coroutines.flow.MutableStateFlow

class MainActivity : ComponentActivity() {

    private lateinit var viewModel: TgsbViewModel

    /** True from being opened as EngineSettings until the tab is shown. */
    private val engineSettingsRequested = MutableStateFlow(false)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        viewModel = ViewModelProvider(this)[TgsbViewModel::class.java]
        // Not when Android rebuilds the screen (rotation, coming back after
        // the process was ended): the tab the user was on is restored then.
        if (savedInstanceState == null) openRequestedTab(intent)
        setContent {
            TgsbApp(viewModel, engineSettingsRequested)
        }
    }

    /** Opened again while it is already open. */
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        openRequestedTab(intent)
    }

    private fun openRequestedTab(intent: Intent) {
        if (intent.component?.className == ENGINE_SETTINGS) engineSettingsRequested.value = true
    }

    private companion object {
        /** The alias in AndroidManifest.xml that res/xml/tts_engine.xml names. */
        const val ENGINE_SETTINGS = "com.tgspeechbox.tts.EngineSettings"
    }
}
