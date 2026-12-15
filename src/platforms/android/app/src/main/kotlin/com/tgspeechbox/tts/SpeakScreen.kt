/*
 * SpeakScreen — Tab 1: "Speak & Basics".
 *
 * Text input, language/voice pickers, speed/pitch sliders, speak/stop.
 * All TalkBack-accessible.
 *
 * License: GPL-3.0
 */

package com.tgspeechbox.tts

import com.tgspeechbox.tts.compose.AccessibleSlider
import com.tgspeechbox.tts.compose.DropdownPicker
import com.tgspeechbox.tts.compose.VoicePicker
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

@Composable
fun SpeakScreen(viewModel: TgsbViewModel) {
    val text by viewModel.textToSpeak.collectAsState()
    val langIndex by viewModel.selectedLanguageIndex.collectAsState()
    val speed by viewModel.speedRate.collectAsState()
    val pitch by viewModel.pitchHz.collectAsState()
    val speaking by viewModel.isSpeaking.collectAsState()
    val ready by viewModel.engineReady.collectAsState()
    val errorMsg by viewModel.errorMessage.collectAsState()

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(20.dp)
    ) {
        // ── Scrollable controls ─────────────────────────────────────
        Column(
            modifier = Modifier
                .weight(1f)
                .verticalScroll(rememberScrollState())
        ) {
            // Title
            Text(
                text = stringResource(R.string.app_name),
                style = MaterialTheme.typography.headlineLarge,
                modifier = Modifier.semantics { heading() }
            )
            Text(
                text = stringResource(R.string.speak_subtitle),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )

            Spacer(Modifier.height(16.dp))

            // Text input
            OutlinedTextField(
                value = text,
                onValueChange = { viewModel.textToSpeak.value = it },
                label = { Text(stringResource(R.string.text_input_label)) },
                placeholder = { Text(stringResource(R.string.text_input_placeholder)) },
                modifier = Modifier
                    .fillMaxWidth()
                    .height(120.dp),
                maxLines = 6
            )

            Spacer(Modifier.height(16.dp))

            // Language dropdown
            DropdownPicker(
                label = stringResource(R.string.language_label),
                items = viewModel.languages.map { it.displayName },
                selectedIndex = langIndex,
                onSelected = { viewModel.onLanguageSelected(it) }
            )

            Spacer(Modifier.height(12.dp))

            // Voice dropdown
            VoicePicker(viewModel)

            Spacer(Modifier.height(16.dp))

            // Speed slider — visual label hidden from TalkBack; slider carries
            // the full accessible name so it's a single swipe target.
            AccessibleSlider(
                label = stringResource(R.string.speed_label),
                displayValue = stringResource(R.string.speed_value, speed),
                value = speed,
                onValueChange = { viewModel.speedRate.value = it },
                valueRange = 0.3f..3.0f,
                steps = 26
            )

            Spacer(Modifier.height(8.dp))

            // Pitch slider
            val pitchInt = pitch.roundToInt()
            AccessibleSlider(
                label = stringResource(R.string.pitch_label),
                displayValue = stringResource(R.string.pitch_value, pitchInt),
                value = pitch,
                onValueChange = { viewModel.pitchHz.value = it },
                valueRange = 40f..300f,
                steps = 51
            )

        }

        // ── Pinned buttons at bottom ────────────────────────────────
        Spacer(Modifier.height(12.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(16.dp)
        ) {
            Button(
                onClick = { viewModel.speak() },
                enabled = ready && !speaking && text.isNotBlank(),
                modifier = Modifier.weight(1f)
            ) {
                Text(stringResource(R.string.speak_button))
            }

            OutlinedButton(
                onClick = { viewModel.stop() },
                enabled = speaking,
                modifier = Modifier.weight(1f)
            ) {
                Text(stringResource(R.string.stop_button))
            }
        }

        // Error / status messages
        if (errorMsg != null) {
            Spacer(Modifier.height(8.dp))
            Text(
                text = errorMsg ?: "",
                color = MaterialTheme.colorScheme.error,
                style = MaterialTheme.typography.bodySmall
            )
        } else if (!ready) {
            Spacer(Modifier.height(8.dp))
            Text(
                text = stringResource(R.string.tts_connecting),
                style = MaterialTheme.typography.bodySmall
            )
        }
    }
}
