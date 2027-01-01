package org.emu386.app

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import java.io.File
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
            later.resultData = try { run(Library(context.applicationContext), intent) ?: "ok" } catch (e: Throwable) { "ERROR $e" }
            later.finish()
        }
    }

    private fun run(library: Library, i: Intent): String? {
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
                when (name) { "second" -> second = value; "cd" -> cd = value; "floppy" -> floppy = value; "video" -> video = value; "sound" -> sound = value; "network" -> network = value; else -> throw IllegalArgumentException("unknown setting $name") }
                save()
            }
            "delete" -> library.delete(image())
            "medium" -> return file!!.inputStream().use { library.addMedium(i.getStringExtra("drive")!!, file.name, it, progress) }
            "insert" -> return Native.insert(i.getStringExtra("drive")!!, library.medium(name)?.path ?: "")
            "text" -> return Native.screenText() ?: "(graphics)"
            "status" -> return Native.status() ?: "(not running)"
            "shot" -> return Native.screenshot(file!!.path).toString()
            else -> throw IllegalArgumentException("unknown command $command")
        }
        return null
    }
}
