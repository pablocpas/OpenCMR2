package io.github.pablocpas.opencmr2

import android.content.Context
import androidx.core.content.edit

/** Separate from controller mappings: a draft editor session never changes play. */
object TouchLayoutStore {
    private fun prefs(context: Context) = context.getSharedPreferences("touch_layout", Context.MODE_PRIVATE)

    fun load(context: Context): TouchLayoutSettings {
        val p = prefs(context)
        fun pad(prefix: String) = TouchPadSettings(
            p.getFloat("${prefix}_scale", 1f), p.getFloat("${prefix}_x", 0f),
            p.getFloat("${prefix}_y", 0f), p.getFloat("${prefix}_rotation", 0f),
            p.getFloat("${prefix}_opacity", 1f),
        )
        return TouchLayoutSettings(
            left = pad("left"), right = pad("right"),
            avoidCutout = p.getBoolean("avoid_cutout", true),
            gearUp = TouchButtonSettings(p.getFloat("gear_up_x", 0.82f), p.getFloat("gear_up_y", 0.40f),
                p.getFloat("gear_up_scale", 1f)),
            gearDown = TouchButtonSettings(p.getFloat("gear_down_x", 0.94f), p.getFloat("gear_down_y", 0.40f),
                p.getFloat("gear_down_scale", 1f)),
        ).normalized()
    }

    fun save(context: Context, settings: TouchLayoutSettings) {
        val layout = settings.normalized()
        prefs(context).edit {
            for ((prefix, pad) in listOf("left" to layout.left, "right" to layout.right)) {
                putFloat("${prefix}_scale", pad.scale)
                putFloat("${prefix}_x", pad.horizontal)
                putFloat("${prefix}_y", pad.vertical)
                putFloat("${prefix}_rotation", pad.rotation)
                putFloat("${prefix}_opacity", pad.opacity)
            }
            putBoolean("avoid_cutout", layout.avoidCutout)
            putFloat("gear_up_x", layout.gearUp.horizontal)
            putFloat("gear_up_y", layout.gearUp.vertical)
            putFloat("gear_down_x", layout.gearDown.horizontal)
            putFloat("gear_down_y", layout.gearDown.vertical)
            putFloat("gear_up_scale", layout.gearUp.scale)
            putFloat("gear_down_scale", layout.gearDown.scale)
        }
    }
}
