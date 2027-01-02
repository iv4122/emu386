package org.emu386.app

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import org.emu386.app.Ui.choose
import org.emu386.app.Ui.dialog
import org.emu386.app.Ui.longWork
import org.emu386.app.Ui.onBack
import org.emu386.app.Ui.pickedFile
import org.emu386.app.Ui.sizeText
import java.io.IOException

/** What all screens share: the library, picking files, and going back. */
abstract class BaseActivity : Activity() {
    val library by lazy { Library(applicationContext) }
    private var picked: ((Uri) -> Unit)? = null
    private var answered: ((Boolean) -> Unit)? = null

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

    /** Asks the user for the microphone or the camera, if Android does not allow it yet. */
    fun askForMicrophone(then: (Boolean) -> Unit) = askFor(Manifest.permission.RECORD_AUDIO, then)
    fun askForCamera(then: (Boolean) -> Unit) = if (PhoneCamera.replaced) then(true) else askFor(Manifest.permission.CAMERA, then)
    private fun askFor(permission: String, then: (Boolean) -> Unit) {
        if (checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED) return then(true)
        answered = then
        requestPermissions(arrayOf(permission), 1)
    }
    override fun onRequestPermissionsResult(request: Int, permissions: Array<String>, results: IntArray) {
        val then = answered ?: return
        answered = null
        val allowed = results.firstOrNull() == PackageManager.PERMISSION_GRANTED
        then(allowed)
        val what = if (permissions.firstOrNull() == Manifest.permission.CAMERA) "camera" else "microphone"
        if (!allowed) dialog("The $what stays off", "Android does not let this app use the $what. If you change your mind: Android's settings, Apps, Emu386, Permissions.").setPositiveButton("OK", null).show()
    }

    /** Lets the user choose which camera of the phone the PC gets. */
    fun chooseCamera(image: PcImage, then: (String) -> Unit) = choose("Camera", CAMERA.map { it.second }, CAMERA.indexOfFirst { it.first == image.camera }) { n ->
        val side = CAMERA[n].first
        when {
            side == "off" -> then(side)
            image.stick.isNotEmpty() -> dialog("Take out the USB stick first", "The PC has one free USB socket, for a stick or for the camera.").setPositiveButton("OK", null).show()
            else -> askForCamera { allowed -> then(if (allowed) side else "off") }
        }
    }

    fun open(uri: Uri) = contentResolver.openInputStream(uri) ?: throw IOException("The file can't be opened.")
    fun checkSpace(bytes: Long) {
        if (bytes > library.freeSpace() - (300L shl 20)) throw IOException("This needs ${sizeText(bytes)}, but only ${sizeText(library.freeSpace())} are free.")
    }

    fun chooseMedium(drive: String, image: PcImage, then: (String) -> Unit) {
        if (drive == "usb" && image.camera != "off") dialog("Switch off the camera first", "The PC has one free USB socket, for a stick or for the camera.").setPositiveButton("OK", null).show()
        else chooseMedium(drive, when (drive) { "cd" -> image.cd; "usb" -> image.stick; else -> image.floppy }, then)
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

    companion object {
        val CAMERA = listOf("off" to "Off: the PC has no camera", "back" to "The camera on the back of this phone", "front" to "The camera on the front")
    }
}
