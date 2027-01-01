package org.emu386.app

import android.annotation.SuppressLint
import android.content.Context
import android.os.Handler
import android.os.Looper
import android.view.MotionEvent
import android.view.View
import kotlin.math.abs
import kotlin.math.hypot

/**
 * Turns touches into a PC mouse, like the touchpad of a laptop: move with one finger, tap to click, tap with two fingers for
 * the right button, tap and then move to drag, move two fingers up and down for the wheel.
 * `faster`: quick movements go further. Not for Windows, which does that itself.
 */
class Touchpad(context: Context, private val faster: Boolean, private val send: (dx: Int, dy: Int, wheel: Int, buttons: Int) -> Unit) : View.OnTouchListener {
    private val density = context.resources.displayMetrics.density
    private val main = Handler(Looper.getMainLooper())
    private var startX = 0f
    private var startY = 0f
    private var x = 0f
    private var y = 0f
    private var restX = 0f
    private var restY = 0f
    private var wheel = 0f
    private var fingers = 0
    private var moved = false
    private var tapAt = 0L
    private var buttons = 0

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouch(v: View, e: MotionEvent): Boolean {
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                place(e)
                startX = x; startY = y
                restX = 0f; restY = 0f; wheel = 0f
                fingers = 1
                moved = false
                if (e.eventTime - tapAt < 250) press(1)  // second tap: a double click, or dragging if the finger moves now
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                fingers = maxOf(fingers, e.pointerCount)
                place(e)
                startX = x; startY = y  // the middle of the fingers, from here on
            }
            MotionEvent.ACTION_POINTER_UP -> place(e, except = e.actionIndex)
            MotionEvent.ACTION_MOVE -> move(e)
            MotionEvent.ACTION_UP -> {
                val tap = !moved && e.eventTime - e.downTime < 300
                tapAt = 0
                if (buttons != 0) press(0)
                else if (tap) { click(if (fingers >= 2) 2 else 1); if (fingers == 1) tapAt = e.eventTime }
            }
            MotionEvent.ACTION_CANCEL -> if (buttons != 0) press(0)
        }
        return true
    }

    private fun place(e: MotionEvent, except: Int = -1) {
        val n = (0 until e.pointerCount).filter { it != except }
        x = n.map(e::getX).average().toFloat()
        y = n.map(e::getY).average().toFloat()
    }

    private fun move(e: MotionEvent) {
        val fromX = x
        val fromY = y
        place(e)
        if (!moved && hypot(x - startX, y - startY) < 8 * density && fingers == 1) return
        moved = moved || fingers == 1 || abs(y - startY) > 12 * density
        val dx = (x - fromX) / density
        val dy = (y - fromY) / density
        if (e.pointerCount >= 2) {
            wheel += dy
            val steps = (wheel / 16).toInt()
            wheel -= steps * 16
            if (steps != 0) send(0, 0, -steps, buttons)
        } else if (fingers == 1) {
            val speed = if (faster) 1f + minOf(hypot(dx, dy) / 12f, 1.5f) else 1f
            restX += dx * speed
            restY += dy * speed
            val sx = restX.toInt()
            val sy = restY.toInt()
            restX -= sx
            restY -= sy
            if (sx != 0 || sy != 0) send(sx, sy, 0, buttons)
        }
    }

    private fun press(b: Int) { buttons = b; send(0, 0, 0, b) }
    private fun click(b: Int) { send(0, 0, 0, b); main.postDelayed({ if (buttons == 0) send(0, 0, 0, 0) }, 70) }
}
