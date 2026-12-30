package com.virtualwiiu.gamepad

import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import kotlin.math.abs

// Matches src/gamepad/buttons.h
object GamePadButtons {
    const val A = 0x8000
    const val B = 0x4000
    const val X = 0x2000
    const val Y = 0x1000
    const val LEFT = 0x0800
    const val RIGHT = 0x0400
    const val UP = 0x0200
    const val DOWN = 0x0100
    const val ZL = 0x0080
    const val ZR = 0x0040
    const val L = 0x0020
    const val R = 0x0010
    const val PLUS = 0x0008
    const val MINUS = 0x0004
    const val HOME = 0x0002
}

class GamePadInputState(private val bridge: NativeBridge) {
    private var hwButtons = 0
    private var touchButtons = 0
    private var hwL3 = false
    private var hwR3 = false
    private var touchL3 = false
    private var touchR3 = false
    private var touchPower = false
    private var hwLx = 0f
    private var hwLy = 0f
    private var hwRx = 0f
    private var hwRy = 0f
    private var touchLx = 0f
    private var touchLy = 0f
    private var touchRx = 0f
    private var touchRy = 0f
    private var touchDown = false
    private var touchX = 0
    private var touchY = 0

    fun setTouchButton(mask: Int, pressed: Boolean) {
        touchButtons = if (pressed) touchButtons or mask else touchButtons and mask.inv()
        flush()
    }

    fun setTouchButtonGroup(groupMask: Int, activeMask: Int) {
        touchButtons = (touchButtons and groupMask.inv()) or (activeMask and groupMask)
        flush()
    }

    fun setTouchLeftStick(x: Float, y: Float) {
        touchLx = x.coerceIn(-1f, 1f)
        touchLy = y.coerceIn(-1f, 1f)
        flush()
    }

    fun setTouchRightStick(x: Float, y: Float) {
        touchRx = x.coerceIn(-1f, 1f)
        touchRy = y.coerceIn(-1f, 1f)
        flush()
    }

    fun setTouchL3(pressed: Boolean) {
        touchL3 = pressed
        flush()
    }

    fun setTouchR3(pressed: Boolean) {
        touchR3 = pressed
        flush()
    }

    fun setTouchPower(pressed: Boolean) {
        touchPower = pressed
        flush()
    }

    fun clearTouchControls() {
        touchButtons = 0
        touchL3 = false
        touchR3 = false
        touchPower = false
        touchLx = 0f
        touchLy = 0f
        touchRx = 0f
        touchRy = 0f
        flush()
    }

    fun releaseScreenTouch() {
        if (touchDown) setScreenTouch(false, touchX, touchY)
    }

    fun setScreenTouch(down: Boolean, x: Int, y: Int) {
        touchDown = down
        touchX = x.coerceIn(0, 853)
        touchY = y.coerceIn(0, 479)
        flush()
    }

    fun onKeyEvent(event: KeyEvent): Boolean {
        val isGamepad = (event.source and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (event.source and InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD ||
            (event.source and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
        if (!isGamepad) return false

        val down = event.action == KeyEvent.ACTION_DOWN
        if (event.action != KeyEvent.ACTION_DOWN && event.action != KeyEvent.ACTION_UP) return false

        when (event.keyCode) {
            KeyEvent.KEYCODE_BUTTON_B -> setHw(GamePadButtons.A, down)
            KeyEvent.KEYCODE_BUTTON_A -> setHw(GamePadButtons.B, down)
            KeyEvent.KEYCODE_BUTTON_Y -> setHw(GamePadButtons.X, down)
            KeyEvent.KEYCODE_BUTTON_X -> setHw(GamePadButtons.Y, down)
            KeyEvent.KEYCODE_DPAD_UP -> setHw(GamePadButtons.UP, down)
            KeyEvent.KEYCODE_DPAD_DOWN -> setHw(GamePadButtons.DOWN, down)
            KeyEvent.KEYCODE_DPAD_LEFT -> setHw(GamePadButtons.LEFT, down)
            KeyEvent.KEYCODE_DPAD_RIGHT -> setHw(GamePadButtons.RIGHT, down)
            KeyEvent.KEYCODE_BUTTON_L1 -> setHw(GamePadButtons.L, down)
            KeyEvent.KEYCODE_BUTTON_R1 -> setHw(GamePadButtons.R, down)
            KeyEvent.KEYCODE_BUTTON_L2 -> setHw(GamePadButtons.ZL, down)
            KeyEvent.KEYCODE_BUTTON_R2 -> setHw(GamePadButtons.ZR, down)
            KeyEvent.KEYCODE_BUTTON_START -> setHw(GamePadButtons.PLUS, down)
            KeyEvent.KEYCODE_BUTTON_SELECT -> setHw(GamePadButtons.MINUS, down)
            KeyEvent.KEYCODE_BUTTON_MODE -> setHw(GamePadButtons.HOME, down)
            KeyEvent.KEYCODE_BUTTON_THUMBL -> { hwL3 = down; flush() }
            KeyEvent.KEYCODE_BUTTON_THUMBR -> { hwR3 = down; flush() }
            else -> return false
        }
        return true
    }

    fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if ((event.source and InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return false
        if (event.action != MotionEvent.ACTION_MOVE) return false

        hwLx = deadzone(event.getAxisValue(MotionEvent.AXIS_X))
        hwLy = -deadzone(event.getAxisValue(MotionEvent.AXIS_Y))
        hwRx = deadzone(event.getAxisValue(MotionEvent.AXIS_Z))
        hwRy = -deadzone(event.getAxisValue(MotionEvent.AXIS_RZ))

        val hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X)
        val hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
        setHwNoFlush(GamePadButtons.LEFT, hatX < -0.5f)
        setHwNoFlush(GamePadButtons.RIGHT, hatX > 0.5f)
        setHwNoFlush(GamePadButtons.UP, hatY < -0.5f)
        setHwNoFlush(GamePadButtons.DOWN, hatY > 0.5f)

        val lt = maxOf(event.getAxisValue(MotionEvent.AXIS_LTRIGGER), event.getAxisValue(MotionEvent.AXIS_BRAKE))
        val rt = maxOf(event.getAxisValue(MotionEvent.AXIS_RTRIGGER), event.getAxisValue(MotionEvent.AXIS_GAS))
        if (lt > 0.25f || rt > 0.25f || (hwButtons and (GamePadButtons.ZL or GamePadButtons.ZR)) != 0) {
            setHwNoFlush(GamePadButtons.ZL, lt > 0.35f)
            setHwNoFlush(GamePadButtons.ZR, rt > 0.35f)
        }
        flush()
        return true
    }

    private fun setHw(mask: Int, down: Boolean) {
        setHwNoFlush(mask, down)
        flush()
    }

    private fun setHwNoFlush(mask: Int, down: Boolean) {
        hwButtons = if (down) hwButtons or mask else hwButtons and mask.inv()
    }

    private fun deadzone(v: Float): Float = if (abs(v) < 0.08f) 0f else v.coerceIn(-1f, 1f)

    private fun flush() {
        val lx = (hwLx + touchLx).coerceIn(-1f, 1f)
        val ly = (hwLy + touchLy).coerceIn(-1f, 1f)
        val rx = (hwRx + touchRx).coerceIn(-1f, 1f)
        val ry = (hwRy + touchRy).coerceIn(-1f, 1f)
        bridge.nativeSetInput(
            hwButtons or touchButtons,
            hwL3 || touchL3, hwR3 || touchR3, touchPower,
            lx, ly, rx, ry,
            touchDown, touchX, touchY,
        )
    }
}
