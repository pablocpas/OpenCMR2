package io.github.pablocpas.opencmr2

import android.content.Context
import androidx.core.content.edit

/** Separate from controller mappings: a draft editor session never changes play. */
object TouchLayoutStore {
    private fun prefs(context: Context) = context.getSharedPreferences("touch_layout", Context.MODE_PRIVATE)

    fun load(context: Context): TouchLayoutSettings {
        val p = prefs(context)
        fun pad(prefix: String, initial: TouchPadSettings = TouchPadSettings()) = TouchPadSettings(
            p.getFloat("${prefix}_scale", initial.scale), p.getFloat("${prefix}_x", initial.horizontal),
            p.getFloat("${prefix}_y", initial.vertical), p.getFloat("${prefix}_rotation", 0f),
            p.getFloat("${prefix}_opacity", 1f),
        )
        return TouchLayoutSettings(pad("left"), pad("right"), p.getBoolean("avoid_cutout", true),
            p.getBoolean("individual", false),
            TouchButton.entries.associateWith { pad("button_$it", it.initial) }).normalized()
    }

    fun save(context: Context, settings: TouchLayoutSettings) {
        val layout = settings.normalized()
        prefs(context).edit {
            fun savePad(prefix: String, pad: TouchPadSettings) {
                putFloat("${prefix}_scale", pad.scale)
                putFloat("${prefix}_x", pad.horizontal)
                putFloat("${prefix}_y", pad.vertical)
                putFloat("${prefix}_rotation", pad.rotation)
                putFloat("${prefix}_opacity", pad.opacity)
            }
            savePad("left", layout.left)
            savePad("right", layout.right)
            layout.buttons.forEach { (button, pad) -> savePad("button_$button", pad) }
            putBoolean("individual", layout.individual)
            putBoolean("avoid_cutout", layout.avoidCutout)
        }
    }
}
