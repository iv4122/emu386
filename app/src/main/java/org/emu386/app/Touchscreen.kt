package org.emu386.app

import android.annotation.SuppressLint
import android.content.Context
import android.os.Handler
import android.os.Looper
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.View
import kotlin.math.abs
import kotlin.math.hypot

/**
 * The pointer of the PC goes to where the finger is: tap to click, hold for the right button, move to drag, two fingers up and
 * down for the wheel, tap with two fingers for the right button. Needs a driver for the USB tablet in the PC.
 * `send`: the place from 0 to MAX, the wheel (up is positive) and the buttons (1 left, 2 right).
 */
class Touchscreen(private val context: Context, private val send: (x: Int, y: Int, wheel: Int, buttons: Int) -> Unit) : View.OnTouchListener {
    private val density = context.resources.displayMetrics.density
    private val main = Handler(Looper.getMainLooper())
    private var startX = 0f     // where the finger came down. A click is there, even if the finger has moved a little
    private var startY = 0f
    private var middle = 0f     // height of the two fingers
    private var wheel = 0f
    private var fingers = 0
    private var scrolled = false
    private var held = false    // long enough for the right button
    private var buttons = 0
    private var tapAt = 0L
    private var tapX = 0f
    private var tapY = 0f
    private var width = 1
    private var height = 1

    private val hold = Runnable {
        held = true
        view?.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
        click(2)
    }
    private val release = Runnable { buttons = 0; at(lastX, lastY) }
    private var view: View? = null
    private var lastX = 0f
    private var lastY = 0f

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouch(v: View, e: MotionEvent): Boolean {
        view = v
        width = v.width
        height = v.height
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                if (buttons != 0) { main.removeCallbacks(release); release.run() }  // the click before this one
                startX = e.x
                startY = e.y
                // No finger hits the same place twice, but for a double click the PC expects that.
                if (e.eventTime - tapAt < 400 && hypot(startX - tapX, startY - tapY) < 32 * density) { startX = tapX; startY = tapY }
                fingers = 1
                scrolled = false
                held = false
                at(startX, startY)
                main.postDelayed(hold, 500)
            }
            MotionEvent.ACTION_POINTER_DOWN -> if (!held && buttons == 0) {
                main.removeCallbacks(hold)
                fingers = maxOf(fingers, e.pointerCount)
                middle = height(e)
                wheel = 0f
            }
            MotionEvent.ACTION_POINTER_UP -> middle = height(e, except = e.actionIndex)
            MotionEvent.ACTION_MOVE -> move(e)
            MotionEvent.ACTION_UP -> {
                main.removeCallbacks(hold)
                if (buttons != 0 && !held) { at(e.x, e.y); release.run() }  // the last bit of the way comes only now
                else if (!held && !scrolled) {
                    click(if (fingers >= 2) 2 else 1)
                    if (fingers == 1) { tapAt = e.eventTime; tapX = startX; tapY = startY }
                }
            }
            MotionEvent.ACTION_CANCEL -> { main.removeCallbacks(hold); if (buttons != 0) release.run() }
        }
        return true
    }

    private fun move(e: MotionEvent) {
        if (held) return
        if (fingers >= 2) {
            if (e.pointerCount < 2) return
            val now = height(e)
            if (!scrolled && abs(now - middle) < 12 * density) return
            scrolled = true
            wheel += (now - middle) / density
            middle = now
            val steps = (wheel / 16).toInt()
            wheel -= steps * 16
            if (steps != 0) at(startX, startY, steps)  // what is on the screen goes with the fingers
            return
        }
        if (buttons == 0) {
            if (hypot(e.x - startX, e.y - startY) < 10 * density) return
            main.removeCallbacks(hold)
            buttons = 1
            at(startX, startY)
        }
        at(e.x, e.y)
    }

    private fun height(e: MotionEvent, except: Int = -1) = (0 until e.pointerCount).filter { it != except }.map(e::getY).average().toFloat()

    private fun click(b: Int) {
        buttons = b
        at(startX, startY)
        main.postDelayed(release, 70)
    }

    private fun at(x: Float, y: Float, wheel: Int = 0) {
        lastX = x
        lastY = y
        // The picture is in the middle of the view, see Screen::draw.
        val w = minOf(width, height * 4 / 3)
        val h = minOf(height, width * 3 / 4)
        fun place(at: Float, size: Int) = (at * MAX / maxOf(size, 1)).toInt().coerceIn(0, MAX)
        send(place(x - (width - w) / 2, w), place(y - (height - h) / 2, h), wheel, buttons)
    }

    private companion object { const val MAX = 0x7FFF }
}
