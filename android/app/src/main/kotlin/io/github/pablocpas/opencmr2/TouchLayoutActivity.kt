package io.github.pablocpas.opencmr2

import android.os.Bundle
import android.widget.FrameLayout
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateRotation
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.Saver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import java.util.Locale

/** The real pad views, with an isolated input sink. Editing never loads the game
 * or sends native key events. Only Save persists the draft, including Reset. */
class TouchLayoutActivity : ComponentActivity() {
    private var preview: TouchControls? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        val bars = WindowCompat.getInsetsController(window, window.decorView)
        bars.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        bars.hide(WindowInsetsCompat.Type.systemBars())
        setContent {
            SetupTheme {
                val locale = LocalConfiguration.current.locales[0]
                var draft by rememberSaveable(stateSaver = layoutSaver) { mutableStateOf(TouchLayoutStore.load(this)) }
                var left by rememberSaveable { mutableStateOf(true) }
                var selected by rememberSaveable { mutableStateOf(TouchButton.LEFT) }
                var testing by rememberSaveable { mutableStateOf(false) }
                var expanded by rememberSaveable { mutableStateOf(false) }
                var held by remember { mutableStateOf(emptySet<Int>()) }

                BoxWithConstraints(Modifier.fillMaxSize().background(Color(0xFF17202B))) {
                    val toolsHeight = (maxHeight - 128.dp).coerceAtLeast(80.dp)
                    AndroidView(
                        factory = { context ->
                            FrameLayout(context).also { parent ->
                                preview = TouchControls(this@TouchLayoutActivity, parent, preview = true) { key, down ->
                                    held = if (down) held + key else held - key
                                }.also { it.applyLayout(draft) }
                            }
                        },
                        update = { preview?.applyLayout(draft) },
                        modifier = Modifier.fillMaxSize(),
                    )

                    if (!testing) Box(Modifier.fillMaxSize().pointerInput(Unit) {
                        awaitEachGesture {
                            val first = awaitFirstDown()
                            val isLeft = first.position.x < size.width / 2f
                            val button = if (draft.individual) preview?.buttonAt(first.position.x, first.position.y) else null
                            if (button != null) selected = button else left = isLeft
                            first.consume()
                            val before = draft
                            var completed = false
                            try {
                                do {
                                    val event = awaitPointerEvent()
                                    val pan = event.calculatePan()
                                    if (button != null) {
                                        preview?.placement(button)?.let { place ->
                                            val pad = draft.buttons.getValue(button)
                                            draft = draft.withButton(button, pad.transform(true, place,
                                                pan.x, pan.y, event.calculateZoom(), 0f))
                                        }
                                    } else if (!draft.individual) {
                                        preview?.placement(isLeft)?.let { place ->
                                            val value = draft.pad(isLeft).transform(isLeft, place,
                                                pan.x, pan.y, event.calculateZoom(), event.calculateRotation())
                                            draft = draft.withPad(isLeft, value)
                                        }
                                    }
                                    event.changes.forEach { it.consume() }
                                    val pressed = event.changes.any { it.pressed }
                                    if (!pressed) completed = true
                                } while (pressed)
                            } finally {
                                // If Android cancels a drag, keep the pre-gesture draft.
                                if (!completed) draft = before
                            }
                        }
                    })

                    // Compact, collapsible tools keep the actual controls visible.
                    Column(Modifier.align(Alignment.TopCenter).safeDrawingPadding().widthIn(max = 580.dp),
                        horizontalAlignment = Alignment.CenterHorizontally) {
                        Surface(color = MaterialTheme.colorScheme.surface.copy(alpha = 0.95f)) {
                            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.SpaceBetween) {
                                    TextButton(onClick = { finish() }) { Text(stringResource(android.R.string.cancel)) }
                                    Text(stringResource(R.string.touch_edit), style = MaterialTheme.typography.titleMedium)
                                    TextButton(onClick = {
                                        preview?.releaseAll()
                                        TouchLayoutStore.save(this@TouchLayoutActivity, draft)
                                        finish()
                                    }) { Text(stringResource(R.string.touch_save)) }
                                }
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    TextButton(onClick = {
                                        preview?.releaseAll()
                                        held = emptySet()
                                        testing = !testing
                                        expanded = false
                                    }) { Text(stringResource(if (testing) R.string.touch_edit_mode else R.string.touch_test)) }
                                    TextButton(onClick = {
                                        preview?.releaseAll()
                                        testing = false
                                        expanded = !expanded
                                    }) { Text(stringResource(R.string.touch_adjustments)) }
                                    TextButton(onClick = {
                                        preview?.releaseAll()
                                        draft = TouchLayoutSettings()
                                    }) { Text(stringResource(R.string.touch_reset)) }
                                }
                            }
                        }
                        if (expanded) Surface(color = MaterialTheme.colorScheme.surface.copy(alpha = 0.97f)) {
                            Column(Modifier.widthIn(max = 360.dp).heightIn(max = toolsHeight)
                                .verticalScroll(rememberScrollState()).padding(horizontal = 16.dp)) {
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    Switch(checked = draft.individual, onCheckedChange = { draft = draft.copy(individual = it) })
                                    Text(stringResource(R.string.touch_individual), Modifier.padding(start = 12.dp))
                                }
                                if (draft.individual) Row(Modifier.horizontalScroll(rememberScrollState()),
                                    horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    TouchButton.entries.forEach { button ->
                                        FilterChip(selected = selected == button, onClick = { selected = button },
                                            label = { Text(stringResource(button.label)) })
                                    }
                                } else Row {
                                    FilterChip(selected = left, onClick = { left = true },
                                        label = { Text(stringResource(R.string.touch_left)) })
                                    Spacer(Modifier.width(12.dp))
                                    FilterChip(selected = !left, onClick = { left = false },
                                        label = { Text(stringResource(R.string.touch_right)) })
                                }
                                val pad = if (draft.individual) draft.buttons.getValue(selected) else draft.pad(left)
                                fun update(value: TouchPadSettings) {
                                    draft = if (draft.individual) draft.withButton(selected, value) else draft.withPad(left, value)
                                }
                                LayoutSlider(R.string.touch_size, pad.scale, 0.8f..1.8f, percent(pad.scale, locale)) {
                                    update(pad.copy(scale = it))
                                }
                                LayoutSlider(R.string.touch_horizontal, pad.horizontal, 0f..1f, percent(pad.horizontal, locale)) {
                                    update(pad.copy(horizontal = it))
                                }
                                LayoutSlider(R.string.touch_vertical, pad.vertical, 0f..1f, percent(pad.vertical, locale)) {
                                    update(pad.copy(vertical = it))
                                }
                                if (!draft.individual) LayoutSlider(R.string.touch_rotation, pad.rotation, -45f..45f,
                                    String.format(locale, "%.0f°", pad.rotation)) {
                                    update(pad.copy(rotation = it))
                                }
                                LayoutSlider(R.string.touch_opacity, pad.opacity, 0.2f..1f, percent(pad.opacity, locale)) {
                                    update(pad.copy(opacity = it))
                                }
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    Switch(checked = draft.avoidCutout, onCheckedChange = { draft = draft.copy(avoidCutout = it) })
                                    Text(stringResource(R.string.touch_cutout), Modifier.padding(start = 12.dp))
                                }
                            }
                        }
                    }
                    if (!expanded) Surface(Modifier.align(Alignment.Center).widthIn(max = 380.dp),
                        color = MaterialTheme.colorScheme.surface.copy(alpha = 0.85f)) {
                        Text(if (testing) {
                            if (held.isEmpty()) stringResource(R.string.touch_test_hint)
                            else held.sorted().joinToString(" · ") { keyLabel(it) }
                        } else stringResource(if (draft.individual) R.string.touch_button_hint else R.string.touch_drag_hint), Modifier.padding(12.dp),
                            style = MaterialTheme.typography.bodyMedium)
                    }
                    // Hardware Back uses the activity default: discard the draft.
                }
            }
        }
    }

    private fun keyLabel(key: Int): String = getString(TouchButton.entries.first { it.key == key }.label)

    override fun onPause() {
        preview?.releaseAll()
        super.onPause()
    }

    override fun onDestroy() {
        preview?.close()
        preview = null
        super.onDestroy()
    }

    private companion object {
        val layoutSaver = Saver<TouchLayoutSettings, FloatArray>(save = { it.values() }, restore = { TouchLayoutSettings.fromValues(it) })
    }
}

@Composable
private fun LayoutSlider(label: Int, value: Float, range: ClosedFloatingPointRange<Float>,
                         display: String, onChange: (Float) -> Unit) {
    Text(stringResource(label) + " · " + display)
    Slider(value = value, onValueChange = onChange, valueRange = range)
}

private fun percent(value: Float, locale: Locale) = String.format(locale, "%.0f%%", value * 100)
