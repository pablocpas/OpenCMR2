package io.github.pablocpas.opencmr2

import android.view.KeyEvent

/** Independent layout. Keep the order for saved editor drafts and the names for preferences. */
enum class TouchButton(val key: Int, val icon: Int, val label: Int, x: Float, y: Float, scale: Float = 1f) {
    LEFT(KeyEvent.KEYCODE_DPAD_LEFT, R.drawable.ic_touch_left, R.string.controllers_left, .02f, .04f, 1.2f),
    RIGHT(KeyEvent.KEYCODE_DPAD_RIGHT, R.drawable.ic_touch_right, R.string.controllers_right, .22f, .04f, 1.2f),
    OK(KeyEvent.KEYCODE_ENTER, R.drawable.ic_touch_ok, R.string.touch_ok, .02f, .33f),
    BACK(KeyEvent.KEYCODE_ESCAPE, R.drawable.ic_touch_back, R.string.touch_back, .20f, .33f),
    LOOK_BACK(KeyEvent.KEYCODE_R, R.drawable.ic_touch_look_back, R.string.touch_look_back, .02f, .56f),
    BRAKE(KeyEvent.KEYCODE_DPAD_DOWN, R.drawable.ic_touch_brake, R.string.touch_brake, .78f, .04f, 1.2f),
    GAS(KeyEvent.KEYCODE_DPAD_UP, R.drawable.ic_touch_accelerate, R.string.touch_accelerate, .98f, .04f, 1.2f),
    HANDBRAKE(KeyEvent.KEYCODE_SPACE, R.drawable.ic_touch_handbrake, R.string.touch_handbrake, .98f, .33f),
    CAMERA(KeyEvent.KEYCODE_C, R.drawable.ic_touch_camera, R.string.touch_camera, .80f, .33f),
    DOWN(KeyEvent.KEYCODE_LEFT_BRACKET, R.drawable.ic_touch_gear_down, R.string.touch_gear_down, .80f, .56f),
    UP(KeyEvent.KEYCODE_RIGHT_BRACKET, R.drawable.ic_touch_gear_up, R.string.touch_gear_up, .98f, .56f);

    val initial = TouchPadSettings(scale, x, y)
}
