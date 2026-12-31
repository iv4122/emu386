package org.emu386.app

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.util.SparseArray
import android.view.HapticFeedbackConstants
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import org.emu386.app.Ui.dp

/**
 * A PC keyboard on the screen. Every key really goes down and up with the finger, so holding and combinations work.
 * Shift, Ctrl and Alt can also be tapped: once for the next key only, twice to lock them, a third time to release them.
 */
@SuppressLint("ViewConstructor")
class PcKeyboard(context: Context, private val send: (Int, Boolean) -> Unit) : View(context) {
    private class Key(val code: Int, val label: String, val shifted: String, val width: Float) {
        val area = RectF()
        val modifier get() = code in MODIFIERS
        val special get() = label.length > 1 || code == BACKSPACE || code in ARROWS
    }
    private enum class Hold { OFF, NEXT, LOCKED }

    /** Wide: the layout of a real keyboard, drawn over the picture. Otherwise ten larger keys per row. */
    var wide = false
        set(v) { if (field != v) { releaseAll(); field = v; rows = if (v) WIDE else NARROW; place(width, height); invalidate() } }
    private var rows: List<List<Key?>> = NARROW
    private val fingers = SparseArray<Key>()
    private val hold = HashMap<Int, Hold>()
    private var usedWith = HashSet<Int>()  // modifiers that were held while another key was pressed

    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val ink = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL) }

    init { contentDescription = "PC keyboard" }

    override fun onSizeChanged(w: Int, h: Int, oldW: Int, oldH: Int) = place(w, h)

    private fun place(w: Int, h: Int) {
        val edge = dp(3f)
        val high = (h - 2 * edge) / rows.size
        rows.forEachIndexed { n, row ->
            val unit = (w - 2 * edge) / row.sumOf { (it?.width ?: 1f).toDouble() }.toFloat()
            var x = edge
            for (key in row) {
                val wide = unit * (key?.width ?: 1f)
                key?.area?.set(x, edge + n * high, x + wide, edge + (n + 1) * high)
                x += wide
            }
        }
    }

    override fun onDraw(canvas: Canvas) {
        val shift = SHIFTS.any { hold[it] != null && hold[it] != Hold.OFF } || (0 until fingers.size()).any { fingers.valueAt(it).code in SHIFTS }
        val gap = dp(2f)
        val round = dp(6f)
        for (row in rows) for (key in row) {
            if (key == null) continue
            val down = fingers.indexOfValue(key) >= 0
            val state = hold[key.code] ?: Hold.OFF
            fill.color = when {
                down || state == Hold.LOCKED -> Ui.ACCENT
                state == Hold.NEXT -> 0xFF2E7269.toInt()
                key.special -> 0xFF222A30.toInt()
                else -> 0xFF36414A.toInt()
            }
            if (wide) fill.alpha = if (down) 230 else 130
            val a = key.area
            canvas.drawRoundRect(a.left + gap, a.top + gap, a.right - gap, a.bottom - gap, round, round, fill)
            ink.color = if (down || state == Hold.LOCKED) Ui.BACK else Ui.TEXT
            val main = if (shift && key.shifted.isNotEmpty()) key.shifted else key.label
            val other = if (key.shifted.isEmpty() || key.shifted.equals(key.label, true)) "" else if (shift) key.label else key.shifted
            ink.textSize = minOf(a.height() * 0.42f, dp(if (key.special && main.length > 1) 13f else 18f))
            val room = a.width() - 4 * gap
            val need = ink.measureText(main)
            if (need > room) ink.textSize *= room / need
            val middle = a.centerY() - (ink.ascent() + ink.descent()) / 2
            canvas.drawText(main, a.centerX() - (if (other.isEmpty()) 0f else a.width() * 0.1f), middle, ink)
            if (other.isNotEmpty()) {
                ink.textSize = minOf(a.height() * 0.26f, dp(11f))
                ink.alpha = 170
                canvas.drawText(other, a.right - a.width() * 0.24f, a.top + a.height() * 0.36f, ink)
                ink.alpha = 255
            }
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        val n = e.actionIndex
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> rows.asSequence().flatten().filterNotNull().firstOrNull { it.area.contains(e.getX(n), e.getY(n)) }?.let { down(e.getPointerId(n), it) }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> up(e.getPointerId(n))
            MotionEvent.ACTION_CANCEL -> releaseAll()
        }
        return true
    }

    private fun down(finger: Int, key: Key) {
        performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
        fingers.put(finger, key)
        if (key.modifier) {
            usedWith.remove(key.code)
            if ((hold[key.code] ?: Hold.OFF) == Hold.OFF) send(key.code, true)
        } else {
            for (n in 0 until fingers.size()) if (fingers.valueAt(n).modifier) usedWith.add(fingers.valueAt(n).code)
            send(key.code, true)
        }
        invalidate()
    }

    private fun up(finger: Int) {
        val key = fingers.get(finger) ?: return
        fingers.remove(finger)
        if (key.modifier) {
            val next = if (key.code in usedWith) Hold.OFF else when (hold[key.code] ?: Hold.OFF) { Hold.OFF -> Hold.NEXT; Hold.NEXT -> Hold.LOCKED; Hold.LOCKED -> Hold.OFF }
            hold[key.code] = next
            if (next == Hold.OFF) send(key.code, false)
        } else {
            send(key.code, false)
            for ((code, state) in hold) if (state == Hold.NEXT) { hold[code] = Hold.OFF; send(code, false) }
        }
        invalidate()
    }

    fun releaseAll() {
        for (n in 0 until fingers.size()) if (!fingers.valueAt(n).modifier) send(fingers.valueAt(n).code, false)
        val pressed = (0 until fingers.size()).map { fingers.valueAt(it) }.filter { it.modifier }.map { it.code } + hold.filterValues { it != Hold.OFF }.keys
        for (code in pressed.toSet()) send(code, false)
        fingers.clear()
        hold.clear()
        usedWith.clear()
        invalidate()
    }

    companion object {
        const val CTRL = 0x1D
        const val ALT = 0x38
        const val DELETE = 0xE053
        private const val BACKSPACE = 0x0E
        private val SHIFTS = setOf(0x2A, 0x36)
        private val MODIFIERS = SHIFTS + setOf(CTRL, ALT, 0xE01D, 0xE038)
        private val ARROWS = setOf(0xE048, 0xE04B, 0xE04D, 0xE050)

        private fun k(code: Int, label: String, width: Float = 1f, shifted: String = "") = Key(code, label, shifted, width)
        /** Neighbouring keys with neighbouring codes. */
        private fun run(first: Int, plain: String, shifted: String = plain.uppercase()) = plain.mapIndexed { n, c -> Key(first + n, c.toString(), shifted[n].toString(), 1f) }
        private fun f(from: Int, to: Int) = (from..to).map { k(if (it <= 10) 0x3A + it else 0x4C + it, "F$it") }
        private fun digits() = run(0x02, "1234567890", "!@#$%^&*()")

        private val NARROW: List<List<Key?>> = listOf(
            listOf(k(0x01, "Esc")) + f(1, 6) + listOf(k(0xE052, "Ins"), k(0xE047, "Home"), k(0xE049, "PgUp")),
            listOf(k(0x0F, "Tab")) + f(7, 12) + listOf(k(DELETE, "Del"), k(0xE04F, "End"), k(0xE051, "PgDn")),
            listOf(k(0x29, "`", 1f, "~")) + run(0x0C, "-=", "_+") + run(0x1A, "[]", "{}") + listOf(k(0x2B, "\\", 1f, "|")) + run(0x27, ";'", ":\"") + listOf(k(0x35, "/", 1f, "?"), k(BACKSPACE, "⌫")),
            digits(),
            run(0x10, "qwertyuiop"),
            run(0x1E, "asdfghjkl") + k(0x1C, "Enter"),
            listOf(k(0x2A, "Shift")) + run(0x2C, "zxcvbnm") + run(0x33, ",.", "<>"),
            listOf(k(CTRL, "Ctrl"), k(0xE05B, "Win"), k(ALT, "Alt"), k(0x39, "Space", 3f), k(0xE04B, "←"), k(0xE048, "↑"), k(0xE050, "↓"), k(0xE04D, "→")),
        )
        private val WIDE: List<List<Key?>> = listOf(
            listOf(k(0x01, "Esc")) + f(1, 12) + listOf(k(0xE037, "PrtSc"), k(0x46, "ScrLk"), k(0xE11D, "Pause"), k(0x45, "NumLk"), k(0xE05D, "Menu")),
            listOf(k(0x29, "`", 1f, "~")) + digits() + run(0x0C, "-=", "_+") + listOf(k(BACKSPACE, "⌫", 2f), k(0xE052, "Ins"), k(0xE047, "Home"), k(0xE049, "PgUp")),
            listOf(k(0x0F, "Tab", 1.5f)) + run(0x10, "qwertyuiop") + run(0x1A, "[]", "{}") + listOf(k(0x2B, "\\", 1.5f, "|"), k(DELETE, "Del"), k(0xE04F, "End"), k(0xE051, "PgDn")),
            listOf(k(0x3A, "Caps", 1.75f)) + run(0x1E, "asdfghjkl;'", "ASDFGHJKL:\"") + listOf(k(0x1C, "Enter", 2.25f), null, null, null),
            listOf(k(0x2A, "Shift", 2.25f)) + run(0x2C, "zxcvbnm,./", "ZXCVBNM<>?") + listOf(k(0x36, "Shift", 2.75f), null, k(0xE048, "↑"), null),
            listOf(k(CTRL, "Ctrl", 1.5f), k(0xE05B, "Win", 1.25f), k(ALT, "Alt", 1.5f), k(0x39, "Space", 6.25f), k(0xE038, "AltGr", 1.5f), k(0xE05C, "Win", 1.25f), k(0xE01D, "Ctrl", 1.75f), k(0xE04B, "←"), k(0xE050, "↓"), k(0xE04D, "→")),
        )

        /** The PC key for a key of a real keyboard, or 0. */
        fun codeOf(e: KeyEvent): Int = if (e.scanCode == 86) 0x56 else ANDROID.get(e.keyCode, 0)
        private val ANDROID = android.util.SparseIntArray().apply {
            fun row(first: Int, vararg keys: Int) = keys.forEachIndexed { n, key -> put(key, first + n) }
            row(0x01, KeyEvent.KEYCODE_ESCAPE)
            row(0x02, 8, 9, 10, 11, 12, 13, 14, 15, 16, 7, KeyEvent.KEYCODE_MINUS, KeyEvent.KEYCODE_EQUALS, KeyEvent.KEYCODE_DEL, KeyEvent.KEYCODE_TAB)
            fun letters(first: Int, text: String) = text.forEachIndexed { n, c -> put(KeyEvent.KEYCODE_A + (c - 'a'), first + n) }
            letters(0x10, "qwertyuiop"); letters(0x1E, "asdfghjkl"); letters(0x2C, "zxcvbnm")
            row(0x1A, KeyEvent.KEYCODE_LEFT_BRACKET, KeyEvent.KEYCODE_RIGHT_BRACKET, KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_CTRL_LEFT)
            row(0x27, KeyEvent.KEYCODE_SEMICOLON, KeyEvent.KEYCODE_APOSTROPHE, KeyEvent.KEYCODE_GRAVE, KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_BACKSLASH)
            row(0x33, KeyEvent.KEYCODE_COMMA, KeyEvent.KEYCODE_PERIOD, KeyEvent.KEYCODE_SLASH, KeyEvent.KEYCODE_SHIFT_RIGHT, KeyEvent.KEYCODE_NUMPAD_MULTIPLY, KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.KEYCODE_SPACE, KeyEvent.KEYCODE_CAPS_LOCK)
            for (n in 0 until 10) put(KeyEvent.KEYCODE_F1 + n, 0x3B + n)
            row(0x57, KeyEvent.KEYCODE_F11, KeyEvent.KEYCODE_F12)
            row(0x45, KeyEvent.KEYCODE_NUM_LOCK, KeyEvent.KEYCODE_SCROLL_LOCK)
            row(0x47, KeyEvent.KEYCODE_NUMPAD_7, KeyEvent.KEYCODE_NUMPAD_8, KeyEvent.KEYCODE_NUMPAD_9, KeyEvent.KEYCODE_NUMPAD_SUBTRACT, KeyEvent.KEYCODE_NUMPAD_4, KeyEvent.KEYCODE_NUMPAD_5, KeyEvent.KEYCODE_NUMPAD_6,
                KeyEvent.KEYCODE_NUMPAD_ADD, KeyEvent.KEYCODE_NUMPAD_1, KeyEvent.KEYCODE_NUMPAD_2, KeyEvent.KEYCODE_NUMPAD_3, KeyEvent.KEYCODE_NUMPAD_0, KeyEvent.KEYCODE_NUMPAD_DOT)
            for ((key, code) in listOf(
                KeyEvent.KEYCODE_NUMPAD_ENTER to 0xE01C, KeyEvent.KEYCODE_CTRL_RIGHT to 0xE01D, KeyEvent.KEYCODE_NUMPAD_DIVIDE to 0xE035, KeyEvent.KEYCODE_SYSRQ to 0xE037,
                KeyEvent.KEYCODE_ALT_RIGHT to 0xE038, KeyEvent.KEYCODE_MOVE_HOME to 0xE047, KeyEvent.KEYCODE_DPAD_UP to 0xE048, KeyEvent.KEYCODE_PAGE_UP to 0xE049, KeyEvent.KEYCODE_DPAD_LEFT to 0xE04B,
                KeyEvent.KEYCODE_DPAD_RIGHT to 0xE04D, KeyEvent.KEYCODE_MOVE_END to 0xE04F, KeyEvent.KEYCODE_DPAD_DOWN to 0xE050, KeyEvent.KEYCODE_PAGE_DOWN to 0xE051, KeyEvent.KEYCODE_INSERT to 0xE052,
                KeyEvent.KEYCODE_FORWARD_DEL to DELETE, KeyEvent.KEYCODE_META_LEFT to 0xE05B, KeyEvent.KEYCODE_META_RIGHT to 0xE05C, KeyEvent.KEYCODE_MENU to 0xE05D, KeyEvent.KEYCODE_BREAK to 0xE11D,
            )) put(key, code)
        }
    }
}
