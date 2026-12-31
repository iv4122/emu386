package org.emu386.app

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.res.Configuration
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.net.Uri
import android.os.Build
import android.provider.OpenableColumns
import android.util.Log
import android.view.Gravity
import android.view.View
import android.view.WindowInsets
import android.widget.ImageButton
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
import kotlin.concurrent.thread

/** Colours and small building blocks that all screens share. */
object Ui {
    const val BACK = 0xFF0F1316.toInt()
    const val CARD = 0xFF1A2025.toInt()
    const val LINE = 0xFF2B343B.toInt()
    const val TEXT = 0xFFE8EDF0.toInt()
    const val SOFT = 0xFF9AA8B1.toInt()
    const val ACCENT = 0xFF4FC3B4.toInt()
    const val WARN = 0xFFF0A35E.toInt()

    fun Context.dp(v: Float) = v * resources.displayMetrics.density
    fun Context.dp(v: Int) = (v * resources.displayMetrics.density + 0.5f).toInt()
    fun View.dp(v: Float) = context.dp(v)
    fun View.dp(v: Int) = context.dp(v)
    val Context.landscape get() = resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE

    fun Context.label(text: CharSequence, size: Float = 15f, color: Int = TEXT, bold: Boolean = false) = TextView(this).apply {
        this.text = text
        textSize = size
        setTextColor(color)
        if (bold) typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    }
    /** A rounded surface that reacts to touch. */
    fun Context.surface(color: Int = CARD, radius: Float = 16f): RippleDrawable {
        val shape = GradientDrawable().apply { setColor(color); cornerRadius = dp(radius) }
        return RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), shape, shape)
    }
    fun Context.iconButton(icon: Int, description: String, action: (View) -> Unit) = ImageButton(this).apply {
        setImageResource(icon)
        imageTintList = ColorStateList.valueOf(TEXT)
        background = RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), null, null)
        contentDescription = description
        tooltipText = description
        setOnClickListener(action)
    }
    fun Context.column(build: LinearLayout.() -> Unit) = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; build() }
    fun Context.row(build: LinearLayout.() -> Unit) = LinearLayout(this).apply { gravity = Gravity.CENTER_VERTICAL; build() }
    fun size(w: Int, h: Int, weight: Float = 0f) = LinearLayout.LayoutParams(w, h, weight)

    /** Keeps the contents out of the way of system bars and camera holes. */
    fun View.padForSystemBars(left: Int = 0, top: Int = 0, right: Int = 0, bottom: Int = 0) = setOnApplyWindowInsetsListener { v, insets ->
        if (Build.VERSION.SDK_INT >= 30) {
            val i = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
            v.setPadding(i.left + left, i.top + top, i.right + right, i.bottom + bottom)
        } else {
            @Suppress("DEPRECATION")
            v.setPadding(insets.systemWindowInsetLeft + left, insets.systemWindowInsetTop + top, insets.systemWindowInsetRight + right, insets.systemWindowInsetBottom + bottom)
        }
        insets
    }

    fun Context.dialog(title: String, message: CharSequence? = null) = AlertDialog.Builder(this).setTitle(title).setMessage(message)
    fun Activity.confirm(title: String, message: String, action: String, then: () -> Unit) {
        dialog(title, message).setNegativeButton("Cancel", null).setPositiveButton(action) { _, _ -> then() }.show()
    }
    fun Activity.problem(title: String, message: String?) {
        Log.w("EMU386", "$title: $message")
        if (!isFinishing) dialog(title, message).setPositiveButton("OK", null).show()
    }
    fun Activity.choose(title: String, options: List<String>, current: Int, then: (Int) -> Unit) {
        AlertDialog.Builder(this).setTitle(title).setSingleChoiceItems(options.toTypedArray(), current) { d, n -> d.dismiss(); then(n) }
            .setNegativeButton("Cancel", null).show()
    }

    /** Runs a long operation on another thread, with a progress window that can cancel it. */
    fun <T> Activity.longWork(title: String, failed: String, work: (Progress) -> T, done: (T) -> Unit) {
        val bar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { max = 100; isIndeterminate = true }
        val box = row { setPadding(dp(24), dp(16), dp(24), 0); addView(bar, size(0, -2, 1f)) }
        val progress = Progress { percent -> runOnUiThread { bar.isIndeterminate = percent < 0; bar.progress = percent } }
        val window = AlertDialog.Builder(this).setTitle(title).setView(box).setCancelable(false).setNegativeButton("Cancel") { _, _ -> progress.cancelled = true }.show()
        window.window?.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        thread(name = "work") {
            val result = runCatching { work(progress) }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                window.dismiss()
                result.onSuccess(done).onFailure { if (it !is Progress.Cancelled) problem(failed, it.message ?: it.toString()) }
            }
        }
    }

    fun Activity.onBack(action: () -> Unit) {
        if (Build.VERSION.SDK_INT >= 33) onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { action() }
    }

    /** Name and size of a file the user has picked. The size is 0 if unknown. */
    fun Context.pickedFile(uri: Uri): Pair<String, Long> {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { c ->
            if (c.moveToFirst()) return (c.getString(0) ?: "disk") to (if (c.isNull(1)) 0L else c.getLong(1))
        }
        return (uri.lastPathSegment ?: "disk") to 0L
    }
    fun sizeText(bytes: Long) = when {
        bytes >= 10L shl 30 -> "${bytes shr 30} GB"
        bytes >= 1L shl 30 -> "%.1f GB".format(java.util.Locale.US, bytes / (1 shl 30).toDouble())
        else -> "${bytes shr 20} MB"
    }
}
