package org.emu386.app

import android.content.Context
import android.os.Handler
import android.os.Looper
import java.util.TimeZone
import java.util.concurrent.Executors
import org.json.JSONObject

/**
 * The one running machine. It lives longer than the screen that shows it. Everything here is called on the main thread;
 * slow work is done one after the other on another thread, and `done` is called on the main thread again.
 */
object Session {
    private val worker = Executors.newSingleThreadExecutor { Thread(it, "session") }
    private val main = Handler(Looper.getMainLooper())
    private val held = LinkedHashSet<Int>()

    /** What is running or paused in memory. */
    var image: PcImage? = null
        private set
    /** The folder of the PC that really runs by now. While one PC takes the place of another, `image` is the new one already. */
    @Volatile var running: String? = null
        private set

    private fun <T> work(done: (T) -> Unit, job: () -> T) {
        worker.execute { val result = job(); main.post { done(result) } }
    }

    /** Goes on from the saved session if there is one, unless `fresh`. The result: whether it did, and the reason if it did not work. */
    fun start(context: Context, library: Library, new: PcImage, fresh: Boolean, done: (resumed: Boolean, error: String?) -> Unit) {
        val previous = image
        image = new
        held.clear()
        val assets = context.applicationContext.assets
        work<Pair<Boolean, String?>>({ (resumed, error) -> if (error != null && image === new) image = null; done(resumed, error) }) {
            running = null
            if (previous != null) { keep(previous); Native.stop() }
            val resume = !fresh && new.state.exists()  // not earlier: this same PC may have been saving its session until now
            if (!resume) new.forgetSession()
            val second = library.find(new.second)
            val now = System.currentTimeMillis()
            val options = JSONObject().put("folder", new.folder.path).put("mips", new.mips).put("interpret", if (new.interpret) 1 else 0).put("microphone", if (new.microphone) 1 else 0).put("camera", if (new.camera != "off") 1 else 0)
                .put("time", (now + TimeZone.getDefault().getOffset(now)) / 1000)
                .put("second", second?.folder?.path ?: "")
                .put("cd", library.medium(new.cd)?.path ?: "").put("floppy", library.medium(new.floppy)?.path ?: "").put("stick", library.medium(new.stick)?.path ?: "")
                .put("state", if (resume) new.state.path else "")
            fun firmware(name: String) = assets.open("firmware/$name").use { it.readBytes() }
            resume to Native.start(options.toString(), firmware(if (new.profile == "nt") "bios-nt.bin" else "bios.bin"), firmware(if (new.video == "cirrus") "vgabios-cirrus.bin" else "vgabios.bin"))
                .also { if (it == null) running = new.folder.name }
        }
    }

    // Keeps the session in a file, so that it survives when Android ends the app.
    private fun keep(image: PcImage): String? {
        Native.pause(true, false)
        Native.screenshot(image.preview.path)
        return Native.saveState(image.state.path, "")
    }

    /** The app is no longer visible: the machine waits in memory, and in a file in case Android ends the app. */
    fun suspend() {
        val image = image ?: return
        releaseKeys()
        work<String?>({}) { keep(image) }
    }
    fun resume() {
        val image = image ?: return
        work<Unit>({}) { Native.pause(false, image.microphone) }
    }
    fun microphone(on: Boolean) {
        val image = image ?: return
        image.microphone = on
        image.save()
        work<Unit>({}) { Native.microphone(on) }
    }

    /** `side`: "back", "front" or "off". */
    fun camera(side: String) {
        val image = image ?: return
        image.camera = side
        image.save()
        work<Unit>({}) { Native.camera(side != "off") }
    }

    /** Renews the picture in the list. Now and then while the machine runs, because at the end its screen is usually black. */
    fun photograph() {
        val image = image ?: return
        work<Unit>({}) { Native.screenshot(image.preview.path) }
    }

    /** Keeps the session in a file and ends the machine. If the result is not null, the machine is still there, paused. */
    fun close(done: (String?) -> Unit) {
        val image = image ?: return done(null)
        releaseKeys()
        this.image = null
        work<String?>({ error -> if (error != null && this.image == null) this.image = image; done(error) }) { keep(image).also { if (it == null) { running = null; Native.stop() } } }
    }

    /** Like pulling the plug. */
    fun switchOff(done: () -> Unit) {
        val image = image ?: return done()
        this.image = null
        held.clear()
        work<Unit>({ done() }) {
            Native.pause(true, false)
            Native.screenshot(image.preview.path)
            running = null
            Native.stop()
            image.forgetSession()
        }
    }

    fun insert(library: Library, drive: String, name: String, done: (String?) -> Unit) {
        val image = image ?: return
        work(done) {
            val error = Native.insert(drive, library.medium(name)?.path ?: "")
            val now = if (error == null) name else ""
            when (drive) { "cd" -> image.cd = now; "usb" -> image.stick = now; else -> image.floppy = now }
            image.save()
            error
        }
    }

    fun key(code: Int, down: Boolean) {
        if (image == null || !(if (down) held.add(code) || true else held.remove(code))) return
        Native.key(code, down)
    }
    fun releaseKeys() {
        for (code in held.reversed()) Native.key(code, false)
        held.clear()
    }
    /** Presses keys together, for example Ctrl+Alt+Del. */
    fun combination(vararg codes: Int) {
        for (code in codes) key(code, true)
        main.postDelayed({ for (code in codes.reversed()) key(code, false) }, 80)
    }
}
