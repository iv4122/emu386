package org.emu386.app

import android.content.Intent
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.Outline
import android.net.Uri
import android.os.Bundle
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.ViewOutlineProvider
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupMenu
import android.widget.ScrollView
import android.widget.Toast
import java.io.File
import java.io.IOException
import org.emu386.app.Ui.choose
import org.emu386.app.Ui.column
import org.emu386.app.Ui.confirm
import org.emu386.app.Ui.dialog
import org.emu386.app.Ui.dp
import org.emu386.app.Ui.iconButton
import org.emu386.app.Ui.label
import org.emu386.app.Ui.longWork
import org.emu386.app.Ui.padForSystemBars
import org.emu386.app.Ui.pickedFile
import org.emu386.app.Ui.problem
import org.emu386.app.Ui.row
import org.emu386.app.Ui.size
import org.emu386.app.Ui.sizeText
import org.emu386.app.Ui.surface

/** The list of systems. Each one is a hard disk that can be started. */
class MainActivity : BaseActivity() {
    private lateinit var cards: LinearLayout

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        cards = column { setPadding(dp(16), dp(4), dp(16), dp(24)) }
        val page = column {
            setBackgroundColor(Ui.BACK)
            addView(row {
                setPadding(dp(20), dp(12), dp(8), dp(8))
                addView(label("Your PCs", 26f, bold = true), size(0, -2, 1f))
                addView(iconButton(R.drawable.ic_add, "Add a system", ::addMenu), size(dp(48), dp(48)))
                addView(iconButton(R.drawable.ic_info, "About") { startActivity(Intent(context, AboutActivity::class.java)) }, size(dp(48), dp(48)))
            })
            addView(ScrollView(context).apply { addView(cards) }, size(-1, 0, 1f))
        }
        setContentView(page)
        page.padForSystemBars()

        library.cleanUp()
        if (!library.freedosInstalled) installFreedos()
        else if (state == null && !follow(intent)) library.find(library.startWithApp)?.let { start(it) }
    }
    override fun onNewIntent(intent: Intent) { super.onNewIntent(intent); follow(intent) }
    override fun onStart() {
        super.onStart()
        refresh()
        if (Session.image != null) Session.close { refresh() }  // no longer shown by a machine screen, so its disk has to be free
    }

    /** A system can be started from outside by its folder name: am start -f 0x04000000 -n org.emu386.app/.MainActivity --es open freedos */
    private fun follow(intent: Intent): Boolean {
        val image = library.find(intent.getStringExtra("open") ?: return false) ?: return false
        intent.removeExtra("open")
        start(image, fresh = intent.getBooleanExtra("fresh", false))
        return true
    }

    private fun start(image: PcImage, fresh: Boolean = false) =
        startActivity(Intent(this, MachineActivity::class.java).putExtra(MachineActivity.FOLDER, image.folder.name).putExtra(MachineActivity.FRESH, fresh))

    private fun installFreedos() {
        val asset = try { assets.open("freedos.zip") } catch (e: IOException) { library.freedosInstalled = true; return }
        longWork("Preparing FreeDOS", "FreeDOS can't be installed", { p -> asset.use { library.accept(library.importFile("freedos", it, p), null, null) } }) {
            library.freedosInstalled = true
            refresh()
        }
    }

    // --- the list

    private fun refresh() {
        cards.removeAllViews()
        val images = library.list()
        for (image in images) cards.addView(card(image), size(-1, -2).apply { topMargin = dp(12) })
        if (images.isEmpty()) cards.addView(label("No systems yet. Tap + to add a hard disk.", 16f, Ui.SOFT).apply { gravity = Gravity.CENTER; setPadding(0, dp(80), 0, 0) })
    }

    private fun card(image: PcImage): View = row {
        background = surface()
        setPadding(dp(12), dp(12), dp(4), dp(12))
        val round = object : ViewOutlineProvider() { override fun getOutline(v: View, o: Outline) = o.setRoundRect(0, 0, v.width, v.height, dp(8f)) }
        addView(FrameLayout(context).apply {
            outlineProvider = round
            clipToOutline = true
            setBackgroundColor(Color.BLACK)
            val picture = image.preview.takeIf { it.isFile }?.let { BitmapFactory.decodeFile(it.path) }
            if (picture != null) addView(ImageView(context).apply { setImageBitmap(picture); scaleType = ImageView.ScaleType.FIT_XY })
            else addView(label(">_", 22f, Ui.SOFT).apply { gravity = Gravity.CENTER })
        }, size(dp(124), dp(93)))
        addView(column {
            setPadding(dp(14), 0, 0, 0)
            addView(label(image.name, 17f, bold = true).apply { maxLines = 2 })
            addView(label("${Library.SYSTEMS[image.system] ?: "Other"}, ${sizeText(image.disk.length())} disk, ${image.ramMb} MB memory", 13f, Ui.SOFT).apply { setPadding(0, dp(2), 0, dp(6)) })
            val paused = image.state.exists()
            addView(label(if (paused) "Paused" else "Off", 13f, if (paused) Ui.ACCENT else Ui.SOFT, bold = true))
            if (library.startWithApp == image.folder.name) addView(label("Starts with the app", 13f, Ui.SOFT))
        }, size(0, -2, 1f))
        addView(iconButton(R.drawable.ic_more, "Actions for ${image.name}") { actions(it, image) }, size(dp(48), dp(48)))
        contentDescription = "${if (image.state.exists()) "Continue" else "Start"} ${image.name}"
        setOnClickListener { start(image) }
    }

    private fun PopupMenu.item(text: String, action: () -> Unit) = menu.add(text).setOnMenuItemClickListener { action(); true }

    private fun actions(at: View, image: PcImage) = PopupMenu(this, at).run {
        val paused = image.state.exists()
        item(if (paused) "Continue" else "Start") { start(image) }
        if (paused) item("Start again…") { confirm("Start ${image.name} again?", "The paused session is lost, like after a power cut.", "Start again") { start(image, fresh = true) } }
        item("Settings") { startActivity(Intent(this@MainActivity, SettingsActivity::class.java).putExtra(MachineActivity.FOLDER, image.folder.name)) }
        val automatic = library.startWithApp == image.folder.name
        item(if (automatic) "Don't start with the app" else "Start with the app") { library.startWithApp = if (automatic) "" else image.folder.name; refresh() }
        item("Duplicate") {
            longWork("Copying ${image.name}", "The copy failed", { p -> checkSpace(image.disk.length() + image.changes.length()); library.duplicate(image, p) }) { refresh() }
        }
        item("Export…") { export(image) }
        item("Reset to clean…") {
            confirm("Reset ${image.name}?", "The hard disk goes back to how it was when you added it. Everything that was changed or installed since then is deleted.", "Reset") {
                longWork("Resetting", "The reset failed", { library.reset(image) }) { refresh() }
            }
        }
        item("Delete…") {
            confirm("Delete ${image.name}?", "The hard disk and everything on it is deleted from this phone.", "Delete") {
                longWork("Deleting", "It can't be deleted", { library.delete(image) }) { refresh() }
            }
        }
        show()
    }

    private fun export(image: PcImage) {
        val then = {
            newFile("${image.folder.name}.zip", "application/zip") { uri ->
                longWork("Exporting ${image.name}", "The export failed", { p ->
                    try {
                        library.export(image, contentResolver.openOutputStream(uri, "wt") ?: throw IOException("The file can't be written."), p)
                    } catch (e: Throwable) {
                        runCatching { android.provider.DocumentsContract.deleteDocument(contentResolver, uri) }  // no half files
                        throw e
                    }
                }) { Toast.makeText(this, "${image.name} is exported", Toast.LENGTH_SHORT).show() }
            }
        }
        if (image.state.exists()) confirm("Export a paused PC?", "The file will hold the disk, but not the paused session. For a clean copy, shut the system down first.", "Export", then) else then()
    }

    // --- adding

    private fun addMenu(at: View) = PopupMenu(this, at).run {
        item("Import a disk (.zip or .img)") { pickFile(::import) }
        item("New empty disk") { ask("New empty disk", "", true) { name, system, megabytes, cd ->
            longWork("Creating", "The disk can't be created", { library.create(name, system, megabytes, cd) }) { refresh() }
        } }
        show()
    }

    private fun import(uri: Uri) {
        val (name, length) = pickedFile(uri)
        longWork("Importing $name", "The import failed", { p ->
            checkSpace(length)
            open(uri).use { if (!name.endsWith(".zip", true)) p.total = length; library.importFile(name, it, p) }
        }) { new ->
            if (new.hasSettings) { library.accept(new, null, null); refresh() }
            else ask("What is on this disk?", new.suggestedName, false, { library.drop(new) }) { title, system, _, _ -> library.accept(new, title, system); refresh() }
        }
    }

    private fun ask(title: String, name: String, new: Boolean, cancelled: () -> Unit = {}, then: (String, String, Int, String) -> Unit) {
        val text = EditText(this).apply { setText(name); hint = "Name"; inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_CAP_SENTENCES; setSelectAllOnFocus(true) }
        var system = "other"
        var megabytes = 4096
        var cd = ""
        val systems = Library.SYSTEMS.toList()
        fun button() = label("", 16f).apply {
            background = surface(Ui.LINE, 10f)
            setPadding(dp(14), dp(14), dp(14), dp(14))
        }
        class Picker(private val first: String, private val options: List<String>, start: Int, private val chosen: (Int) -> Unit) {
            private var now = start
            val view = button().apply { setOnClickListener { choose(first, options, now, ::set) } }
            init { set(start) }
            fun set(n: Int) { now = n; view.text = "$first: ${options[n]}"; chosen(n) }
        }
        fun cdPicker() = button().apply {
            fun show() { this.text = "Install from CD: ${cd.ifEmpty { "none" }}" }
            setOnClickListener { chooseMedium("cd", cd) { cd = it; show() } }
            show()
        }
        val box = column {
            setPadding(dp(24), dp(8), dp(24), 0)
            addView(text)
            val disk = Picker("Size", SIZES.map { sizeText(it.toLong() shl 20) }, SIZES.indexOf(megabytes)) { megabytes = SIZES[it] }
            addView(Picker("System", systems.map { it.second }, systems.size - 1) {
                system = systems[it].first
                disk.set(SIZES.indexOf(if (system in Library.NEWER) 10240 else 4096))
            }.view, size(-1, -2).apply { topMargin = dp(12) })
            if (new) {
                addView(disk.view, size(-1, -2).apply { topMargin = dp(8) })
                addView(cdPicker(), size(-1, -2).apply { topMargin = dp(8) })
            }
        }
        dialog(title).setView(box).setNegativeButton("Cancel") { _, _ -> cancelled() }.setOnCancelListener { cancelled() }
            .setPositiveButton("Add") { _, _ -> then(text.text.toString().trim().ifEmpty { Library.SYSTEMS[system]!! }, system, megabytes, cd) }.show()
    }

    private companion object { val SIZES = listOf(500, 1024, 2048, 4096, 8192, 10240, 16384, 32768) }
}
