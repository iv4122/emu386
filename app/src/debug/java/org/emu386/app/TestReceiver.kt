package org.emu386.app

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View
import java.io.File
import java.util.concurrent.CountDownLatch
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject

/**
 * Lets tools/phone_app.sh drive the app through adb. Only in debug builds, and only adb may call it (see the manifest).
 * am broadcast -n org.emu386.app/.TestReceiver --es do COMMAND [--es image FOLDER] [--es file PATH] [--es name NAME]
 */
class TestReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val later = goAsync()
        thread {
            later.resultData = try { run(context, Library(context.applicationContext), intent) ?: "ok" } catch (e: Throwable) { "ERROR $e" }
            later.finish()
        }
    }

    private fun run(context: Context, library: Library, i: Intent): String? {
        val progress = Progress {}
        val file = i.getStringExtra("file")?.let(::File)
        val name = i.getStringExtra("name") ?: ""
        fun image() = library.find(i.getStringExtra("image") ?: "") ?: throw IllegalArgumentException("no such image")
        when (val command = i.getStringExtra("do")) {
            "list" -> return JSONArray(library.list().map { JSONObject().put("folder", it.folder.name).put("name", it.name).put("paused", it.state.exists()).put("changed", it.changes.exists()) }).toString()
            "import" -> return file!!.inputStream().use { library.importFile(file.name, it, progress) }.let { library.accept(it, name.ifEmpty { null }, "freedos") }.folder.name
            "export" -> file!!.outputStream().use { library.export(image(), it, progress) }
            "duplicate" -> return library.duplicate(image(), progress).folder.name
            "create" -> return library.create(name, i.getStringExtra("system") ?: "other", i.getIntExtra("mb", 100), i.getStringExtra("cd") ?: "").folder.name
            "reset" -> library.reset(image())
            "set" -> image().run {
                val value = i.getStringExtra("value")!!
                when (name) { "second" -> second = value; "cd" -> cd = value; "floppy" -> floppy = value; "video" -> video = value; "sound" -> sound = value; "network" -> network = value; "usb" -> usb = value; "stick" -> stick = value; "touch" -> touch = value; else -> throw IllegalArgumentException("unknown setting $name") }
                save()
            }
            "delete" -> library.delete(image())
            "medium" -> return file!!.inputStream().use { library.addMedium(i.getStringExtra("drive")!!, file.name, it, progress) }
            "insert" -> return Native.insert(i.getStringExtra("drive")!!, library.medium(name)?.path ?: "")
            "point" -> { if (!Native.pointerReady()) return "no pointer"; Native.point(i.getIntExtra("x", 0), i.getIntExtra("y", 0), i.getIntExtra("wheel", 0), i.getIntExtra("buttons", 0)) }
            "fingers" -> fingers(context, i)
            "power" -> Native.powerButton()
            "microphone" -> { Native.microphoneTone(i.getIntExtra("hertz", 700)); Native.microphone(i.getBooleanExtra("on", true)) }  // always a tone: no test hears the room
            "text" -> return Native.screenText() ?: "(graphics)"
            "running" -> return Session.running ?: "nothing"
            "status" -> return Native.status() ?: "(not running)"
            "shot" -> return Native.screenshot(file!!.path).toString()
            else -> throw IllegalArgumentException("unknown command $command")
        }
        return null
    }

    private fun onMain(action: () -> Unit) {
        val done = CountDownLatch(1)
        Handler(Looper.getMainLooper()).post { action(); done.countDown() }
        done.await()
    }

    /** Two fingers, which `adb shell input` can't do: they come down at x, y (the picture is 800 by 600) and move `steps` times by `dy`. */
    private fun fingers(context: Context, i: Intent) {
        val view = View(context).apply { layout(0, 0, 800, 600) }
        val screen = Touchscreen(context) { x, y, wheel, buttons -> Native.point(x, y, wheel, buttons) }
        val x = i.getIntExtra("x", 0).toFloat()
        var y = i.getIntExtra("y", 0).toFloat()
        val down = SystemClock.uptimeMillis()
        val fingers = Array(2) { n -> MotionEvent.PointerProperties().apply { id = n; toolType = MotionEvent.TOOL_TYPE_FINGER } }
        fun send(action: Int, count: Int) = onMain {
            val places = Array(2) { n -> MotionEvent.PointerCoords().apply { this.x = x + 100 * n; this.y = y; pressure = 1f } }
            val e = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, count, fingers, places, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0)
            screen.onTouch(view, e)
            e.recycle()
        }
        val second = 1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT
        send(MotionEvent.ACTION_DOWN, 1)
        send(MotionEvent.ACTION_POINTER_DOWN or second, 2)
        repeat(i.getIntExtra("steps", 0)) { y += i.getIntExtra("dy", 0); Thread.sleep(16); send(MotionEvent.ACTION_MOVE, 2) }
        send(MotionEvent.ACTION_POINTER_UP or second, 2)
        send(MotionEvent.ACTION_UP, 1)
        Thread.sleep(200)
    }
}
