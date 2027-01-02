package org.emu386.app

import android.annotation.SuppressLint
import android.content.res.Configuration
import android.graphics.Color
import android.opengl.GLSurfaceView
import android.media.AudioManager
import android.os.Build
import android.os.Bundle
import android.view.Choreographer
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.PopupMenu
import android.widget.TextView
import android.widget.Toast
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import org.emu386.app.Ui.choose
import org.emu386.app.Ui.column
import org.emu386.app.Ui.confirm
import org.emu386.app.Ui.dialog
import org.emu386.app.Ui.dp
import org.emu386.app.Ui.iconButton
import org.emu386.app.Ui.label
import org.emu386.app.Ui.landscape
import org.emu386.app.Ui.padForSystemBars
import org.emu386.app.Ui.problem
import org.json.JSONObject

/** The screen, keyboard and mouse of the running machine. */
class MachineActivity : BaseActivity() {
    private lateinit var image: PcImage
    private lateinit var root: FrameLayout
    private lateinit var screen: GLSurfaceView
    private lateinit var keyboard: PcKeyboard
    private lateinit var bar: LinearLayout
    private lateinit var titles: LinearLayout
    private lateinit var speed: TextView
    private lateinit var cover: TextView
    private var keyboardWanted = true
    private var keyboardWantedWide = false
    private var visible = false
    private var ready = false
    private var leaving = false
    private var lastStatus = 0L
    private var looks = 0
    private val camera by lazy { PhoneCamera(this) }
    @Volatile private var drawn = 0L
    /** Android can still call an old screen when the next PC is already running. */
    private val mine get() = Session.image === image

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        image = library.find(intent.getStringExtra(FOLDER) ?: "") ?: return finish()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        volumeControlStream = AudioManager.STREAM_MUSIC  // the volume keys also work while it is silent
        if (Build.VERSION.SDK_INT >= 28) window.attributes = window.attributes.apply { layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES }
        build()
        val fresh = intent.getBooleanExtra(FRESH, false)
        intent.removeExtra(FRESH)  // not again if Android recreates this screen
        val running = Session.image
        if (running?.folder == image.folder && !fresh) { image = running; ready = true; cover.visibility = View.GONE }
        else begin(fresh)
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun build() {
        screen = GLSurfaceView(this).apply {
            contentDescription = "Screen of the PC"
            setEGLContextClientVersion(3)
            setEGLConfigChooser(8, 8, 8, 0, 0, 0)
            preserveEGLContextOnPause = true
            setRenderer(object : GLSurfaceView.Renderer {
                private var w = 0
                private var h = 0
                override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) = Native.screenCreate()
                override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) { w = width; h = height }
                override fun onDrawFrame(gl: GL10?) {
                    drawn = Native.newestPicture()  // before drawing: a newer one that comes meanwhile is drawn again
                    Native.screenDraw(w, h)
                }
            })
            renderMode = GLSurfaceView.RENDERMODE_WHEN_DIRTY
            val touchpad = Touchpad(context, faster = !image.system.startsWith("win")) { dx, dy, wheel, buttons -> if (ready) Native.mouse(dx, dy, wheel, buttons) }
            val touchscreen = Touchscreen(context) { x, y, wheel, buttons -> if (ready) Native.point(x, y, wheel, buttons) }
            var now: View.OnTouchListener = touchpad
            setOnTouchListener { v, e ->
                // While a system starts, or has no driver for the tablet, it still has a PS/2 mouse.
                if (e.actionMasked == MotionEvent.ACTION_DOWN) now = if (image.touch == "direct" && ready && Native.pointerReady()) touchscreen else touchpad
                now.onTouch(v, e)
            }
        }
        keyboard = PcKeyboard(this) { code, down -> if (ready && mine) Session.key(code, down) }
        speed = label("", 12f, Ui.SOFT)
        titles = column {
            addView(label(image.name, 16f, bold = true).apply { isSingleLine = true })
            addView(speed)
        }
        bar = LinearLayout(this)
        cover = label("", 16f, Ui.SOFT).apply { gravity = Gravity.CENTER; setBackgroundColor(Color.BLACK); isClickable = true }
        root = FrameLayout(this).apply {
            setBackgroundColor(Color.BLACK)
            addView(screen)
            addView(keyboard)
            addView(bar)
            addView(cover)
        }
        setContentView(root)
        root.padForSystemBars()
        root.addOnLayoutChangeListener { _, l, t, r, b, ol, ot, or, ob -> if (r - l != or - ol || b - t != ob - ot) root.post(::arrange) }
        arrange()
    }

    /** Upright: picture above the keyboard. Sideways: the picture as large as possible, the keyboard is drawn over it. */
    private fun arrange() {
        val wide = landscape
        val w = root.width - root.paddingLeft - root.paddingRight
        val h = root.height - root.paddingTop - root.paddingBottom
        val barSize = dp(52)
        bar.removeAllViews()
        bar.orientation = if (wide) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
        bar.gravity = if (wide) Gravity.CENTER_HORIZONTAL else Gravity.CENTER_VERTICAL
        if (!wide) bar.addView(titles, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = dp(16) })
        val buttons = listOf(
            iconButton(R.drawable.ic_keyboard, "Keyboard") { if (landscape) keyboardWantedWide = !keyboardWantedWide else keyboardWanted = !keyboardWanted; arrange() },
            iconButton(R.drawable.ic_disc, "CD, floppy and USB stick") { media() },
            iconButton(R.drawable.ic_more, "Menu", ::menu),
        )
        for (b in buttons) bar.addView(b.apply { isFocusable = false }, LinearLayout.LayoutParams(barSize, barSize))  // the keys belong to the PC
        bar.layoutParams = if (wide) FrameLayout.LayoutParams(barSize, -2, Gravity.END or Gravity.TOP) else FrameLayout.LayoutParams(-1, barSize, Gravity.TOP)

        val show = if (wide) keyboardWantedWide else keyboardWanted
        if (!show || keyboard.wide != wide) keyboard.releaseAll()
        keyboard.wide = wide
        keyboard.visibility = if (show) View.VISIBLE else View.GONE
        val picture = if (wide) h else w * 3 / 4
        val keys = if (wide) h * 62 / 100 else minOf(dp(52) * 8, maxOf(h - barSize - picture, dp(36) * 8))
        keyboard.layoutParams = FrameLayout.LayoutParams(-1, maxOf(keys, 1), Gravity.BOTTOM)
        screen.layoutParams = if (wide) FrameLayout.LayoutParams(-1, -1)
            else FrameLayout.LayoutParams(-1, if (show && h > 0) maxOf(minOf(picture, h - barSize - keys), 1) else -1).apply { topMargin = barSize }
        cover.layoutParams = FrameLayout.LayoutParams(-1, -1)
        systemBars(hidden = wide)
        screen.requestRender()
    }

    private fun systemBars(hidden: Boolean) {
        if (Build.VERSION.SDK_INT >= 30) window.insetsController?.run {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            if (hidden) hide(WindowInsets.Type.systemBars()) else show(WindowInsets.Type.systemBars())
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = if (hidden) View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION else 0
        }
    }

    override fun onConfigurationChanged(new: Configuration) { super.onConfigurationChanged(new); arrange() }

    // --- running

    private fun begin(fresh: Boolean) {
        ready = false
        cover.text = if (!fresh && image.state.exists()) "Continuing…" else "Starting…"
        cover.visibility = View.VISIBLE
        Session.start(this, library, image, fresh) { resumed, error ->
            when {
                isDestroyed -> {}
                error == null -> {
                    ready = mine
                    cover.visibility = View.GONE
                    if (!visible) Session.suspend()
                    else if (ready) permissions()
                    screen.requestRender()
                }
                resumed -> dialog("The paused session can't be continued", "Reason: $error.\n\nYou can start the PC again. Its disk is as it was last written, like after a power cut.")
                    .setPositiveButton("Start again") { _, _ -> begin(true) }.setNegativeButton("Back") { _, _ -> finish() }.setOnCancelListener { finish() }.show()
                else -> dialog("${image.name} can't start", error).setPositiveButton("OK") { _, _ -> finish() }.setOnCancelListener { finish() }.show()
            }
        }
    }

    /** The settings may come from a time when Android still allowed these. One question after the other. */
    private fun permissions() {
        val next = { if (image.camera != "off") askForCamera { allowed -> if (!allowed && mine) Session.camera("off") } }
        if (image.microphone) askForMicrophone { allowed -> if (!allowed && mine) Session.microphone(false); next() } else next()
    }

    private val everyFrame = object : Choreographer.FrameCallback {
        override fun doFrame(now: Long) {
            if (!visible) return
            if (ready) {
                if (Native.newestPicture() != drawn) screen.requestRender()
                camera.look(if (mine) image.camera else "off")
                if (now - lastStatus > 500_000_000) { lastStatus = now; look() }
            }
            Choreographer.getInstance().postFrameCallback(this)
        }
    }

    private fun look() {
        val s = JSONObject(Native.status() ?: return)
        speed.text = if (s.getBoolean("paused")) "paused" else "${s.getInt("mips")} million instructions/s, ${s.getInt("busy")}% busy"
        if (s.getBoolean("off")) {
            Toast.makeText(this, "${image.name} has switched off", Toast.LENGTH_SHORT).show()
            off()
        } else if (++looks % 40 == 0) Session.photograph()  // every 20 seconds
    }

    private fun off() { ready = false; leaving = true; Session.switchOff(::finish) }

    override fun onStart() {
        super.onStart()
        visible = true
        if (!::screen.isInitialized) return
        if (ready && !mine) return finish()  // another PC was started since then
        screen.onResume()
        if (ready) Session.resume()
        Choreographer.getInstance().postFrameCallback(everyFrame)
    }
    override fun onStop() {
        super.onStop()
        visible = false
        if (!::screen.isInitialized) return
        camera.close()
        screen.onPause()
        if (!mine) return
        keyboard.releaseAll()
        if (ready && !leaving) Session.suspend()
    }

    /** Back keeps the session, like closing the lid of a laptop. */
    override fun goBack() {
        if (!ready || leaving) return
        leaving = true
        keyboard.releaseAll()
        cover.text = "Saving…"
        cover.setBackgroundColor(0xA0000000.toInt())
        cover.visibility = View.VISIBLE
        Session.close { error ->
            if (error == null) return@close finish()
            leaving = false
            cover.visibility = View.GONE
            dialog("The session can't be kept", "Reason: $error.").setPositiveButton("Go on") { _, _ -> Session.resume() }
                .setNegativeButton("Switch off") { _, _ -> off() }.setOnCancelListener { Session.resume() }.show()
        }
    }

    // --- controls

    private fun media() {
        if (!ready) return
        val drives = listOf(Triple("cd", "CD", image.cd), Triple("floppy", "Floppy A", image.floppy), Triple("usb", "USB stick", image.stick)).filter { it.first != "usb" || image.usb != "none" }
        dialog("Insert or remove").setItems(drives.map { (drive, title, name) -> "$title: ${name.ifEmpty { if (drive == "usb") "none" else "empty" }}" }.toTypedArray()) { _, n ->
            val drive = drives[n].first
            chooseMedium(drive, image) { name ->
                Session.insert(library, drive, name) { error -> if (error != null) problem("$name can't be inserted", error) }
            }
        }.show()
    }

    private fun menu(at: View) {
        if (!ready) return
        PopupMenu(this, at).apply {
            fun item(text: String, action: () -> Unit) = menu.add(text).setOnMenuItemClickListener { action(); true }
            item("Ctrl+Alt+Del") { Session.combination(PcKeyboard.CTRL, PcKeyboard.ALT, PcKeyboard.DELETE) }
            item("Special keys…") { choose("Special keys", SPECIAL.map { it.first }, -1) { Session.combination(*SPECIAL[it].second) } }
            if (image.usb != "none") item(if (image.touch == "direct") "Use the screen as a touchpad" else "Pointer goes to the finger") { switchTouch() }
            if (image.sound != "none") item(if (image.microphone) "Microphone: switch off" else "Microphone: switch on") { switchMicrophone() }
            if (image.usb != "none" && image.profile == "nt") item("Camera…") { switchCamera() }
            item("Pause and close") { goBack() }
            if (image.profile == "nt") item("Power button: shut down") { Native.powerButton() }
            item("Reset…") { confirm("Reset the PC?", "Like the reset button: unsaved work in the PC is lost.", "Reset") { Native.reset() } }
            item("Switch off…") { confirm("Switch off the PC?", "Like pulling the plug: unsaved work in the PC is lost. It is better to shut down the system in the PC first.", "Switch off", ::off) }
            show()
        }
    }

    private fun switchTouch() {
        image.touch = if (image.touch == "direct") "touchpad" else "direct"
        image.save()
        if (image.touch == "direct" && !Native.pointerReady()) Toast.makeText(this, "This works as soon as the system in the PC uses the USB pointer", Toast.LENGTH_LONG).show()
    }

    private fun switchMicrophone() {
        if (image.microphone) return Session.microphone(false)
        askForMicrophone { allowed ->
            if (!allowed || !ready || !mine) return@askForMicrophone
            Session.microphone(true)
            Toast.makeText(this, "The PC can record now. The microphone is only open while it does.", Toast.LENGTH_LONG).show()
        }
    }

    private fun switchCamera() = chooseCamera(image) { side ->
        if (!ready || !mine || side == image.camera) return@chooseCamera
        if (image.camera == "off") Toast.makeText(this, "The PC has a USB camera now. The first time, Windows XP needs a few minutes to install it. The phone's camera is only open while a program in the PC uses it.", Toast.LENGTH_LONG).show()
        Session.camera(side)
    }

    override fun dispatchKeyEvent(e: KeyEvent): Boolean {
        val code = if (e.isSystem) 0 else PcKeyboard.codeOf(e)
        if (code == 0 || !ready) return super.dispatchKeyEvent(e)
        // The emulated keyboard repeats held keys by itself.
        if (e.repeatCount == 0) Session.key(code, e.action == KeyEvent.ACTION_DOWN)
        return true
    }

    companion object {
        const val FOLDER = "folder"
        const val FRESH = "fresh"
        private val SPECIAL = listOf(
            "Print Screen" to intArrayOf(0xE037), "Pause" to intArrayOf(0xE11D), "Ctrl+C" to intArrayOf(0x1D, 0x2E), "Alt+Tab" to intArrayOf(0x38, 0x0F), "Alt+F4" to intArrayOf(0x38, 0x3E),
            "Ctrl+Esc" to intArrayOf(0x1D, 0x01), "Alt+Enter" to intArrayOf(0x38, 0x1C), "Menu key" to intArrayOf(0xE05D), "Caps Lock" to intArrayOf(0x3A), "Num Lock" to intArrayOf(0x45), "Scroll Lock" to intArrayOf(0x46),
        )
    }
}
