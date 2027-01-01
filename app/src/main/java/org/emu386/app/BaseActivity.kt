package org.emu386.app

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import org.emu386.app.Ui.choose
import org.emu386.app.Ui.longWork
import org.emu386.app.Ui.onBack
import org.emu386.app.Ui.pickedFile
import org.emu386.app.Ui.sizeText
import java.io.IOException

/** What all screens share: the library, picking files, and going back. */
abstract class BaseActivity : Activity() {
    val library by lazy { Library(applicationContext) }
    private var picked: ((Uri) -> Unit)? = null

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        onBack(::goBack)
    }
    open fun goBack() = finish()
    @Deprecated("only called before Android 13")
    override fun onBackPressed() = goBack()

    private fun ask(intent: Intent, then: (Uri) -> Unit) {
        picked = then
        @Suppress("DEPRECATION")
        startActivityForResult(intent.addCategory(Intent.CATEGORY_OPENABLE), 1)
    }
    fun pickFile(then: (Uri) -> Unit) = ask(Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*"), then)
    fun newFile(name: String, type: String, then: (Uri) -> Unit) = ask(Intent(Intent.ACTION_CREATE_DOCUMENT).setType(type).putExtra(Intent.EXTRA_TITLE, name), then)

    @Deprecated("the replacement needs AndroidX")
    override fun onActivityResult(request: Int, result: Int, data: Intent?) {
        val then = picked
        picked = null
        val uri = data?.data
        if (result == RESULT_OK && uri != null) then?.invoke(uri)
    }

    fun open(uri: Uri) = contentResolver.openInputStream(uri) ?: throw IOException("The file can't be opened.")
    fun checkSpace(bytes: Long) {
        if (bytes > library.freeSpace() - (300L shl 20)) throw IOException("This needs ${sizeText(bytes)}, but only ${sizeText(library.freeSpace())} are free.")
    }

    /** Lets the user choose a CD, a floppy or a USB stick, or add one. The result is a name for Library.medium, empty for an empty drive. */
    fun chooseMedium(drive: String, current: String, then: (String) -> Unit) {
        val names = library.mediaFiles(drive).map { it.name }
        choose(when (drive) { "cd" -> "CD drive"; "usb" -> "USB stick"; else -> "Floppy drive A:" }, listOf(if (drive == "usb") "None" else "Empty") + names + "Add a file…", if (current.isEmpty()) 0 else names.indexOf(current) + 1) { n ->
            when {
                n == 0 -> then("")
                n <= names.size -> then(names[n - 1])
                else -> pickFile { uri ->
                    val (name, size) = pickedFile(uri)
                    longWork("Copying $name", "The file can't be used", { p ->
                        checkSpace(size)
                        p.total = size
                        open(uri).use { library.addMedium(drive, name, it, p) }
                    }, then)
                }
            }
        }
    }
}
