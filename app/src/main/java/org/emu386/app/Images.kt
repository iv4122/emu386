package org.emu386.app

import android.content.Context
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.io.RandomAccessFile
import java.util.zip.Deflater
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream
import org.json.JSONException
import org.json.JSONObject

/** A system the user can start: a folder with a hard disk and its settings. The format is described in core/machine/library.h. */
class PcImage(val folder: File) {
    private val file = File(folder, "machine.json")
    private val json = try { JSONObject(file.readText()) } catch (e: JSONException) { JSONObject() }
    private fun text(key: String, otherwise: String = "") = object {
        operator fun getValue(image: PcImage, p: Any?): String = json.optString(key, otherwise)
        operator fun setValue(image: PcImage, p: Any?, v: String) { json.put(key, v) }
    }

    var name by text("name")
    var system by text("system")
    /** Order of the drives: c = hard disk, d = CD, a = floppy. */
    var boot by text("boot")
    /** Folder name of another image, or empty. */
    var second by text("second")
    /** File names in the media folder, or empty. */
    var cd by text("cd")
    var floppy by text("floppy")
    var stick by text("stick")
    /** "win98" or "nt": which PC it is. Decided when the system is installed. See core/machine/machine.h. */
    val profile by text("profile", "win98")
    /** The cards, see core/machine/library.h. Images from before version 0.8 do not name them, USB came with 0.9. */
    var video by text("video", "vga")
    var sound by text("sound", "none")
    var network by text("network", "none")
    var usb by text("usb", "none")
    /** "direct": the pointer goes to the finger, if the PC can do that. "touchpad": always like the touchpad of a laptop. */
    var touch by text("touch", "direct")
    /** Whether the PC hears this phone's microphone. */
    var microphone: Boolean
        get() = json.optBoolean("microphone", false)
        set(v) { json.put("microphone", v) }
    /** What the PC's USB camera shows: "back" or "front" camera of this phone. "off": the PC has no camera. */
    var camera by text("camera", "off")
    var ramMb: Int
        get() = json.optInt("ram_mb", 64)
        set(v) { json.put("ram_mb", v) }
    /** Million instructions per second, 0 = as fast as the phone can. */
    var mips: Int
        get() = json.optInt("mips", 0)
        set(v) { json.put("mips", v) }
    /** Without the compiler: slower, same results. For finding out whether the compiler is the reason for a problem. */
    var interpret: Boolean
        get() = json.optBoolean("interpret", false)
        set(v) { json.put("interpret", v) }

    val disk get() = File(folder, json.optString("disk", "disk.img"))
    val changes get() = File(folder, "changes.emu")
    val state get() = File(folder, "state.emu")
    val preview get() = File(folder, "screen.png")

    init {
        if (name.isEmpty()) name = folder.name
        if (boot.isEmpty()) boot = "cda"
    }

    fun save() {
        val new = File(folder, "machine.json.new")
        new.writeText(json.toString(2))
        if (!new.renameTo(file)) throw IOException("can't write ${file.name}")
    }
    fun forgetSession() { state.delete() }
}

/** How far a long operation is. `step` throws when the user has cancelled. */
class Progress(private val show: (Int) -> Unit) {
    @Volatile var cancelled = false
    var total = 0L
    private var done = 0L
    private var shown = -1
    fun step(bytes: Int) {
        if (cancelled) throw Cancelled()
        done += bytes
        val percent = if (total > 0) (done * 100 / total).toInt().coerceIn(0, 100) else -1
        if (percent != shown) { shown = percent; show(percent) }
    }
    class Cancelled : IOException("Cancelled")
}

/** All images and media of the app. They are in the app's own folder on the internal storage and disappear with the app. */
class Library(context: Context) {
    private val root = context.getExternalFilesDir(null) ?: context.filesDir
    private val images = File(root, "images").apply { mkdirs() }
    private val media = File(root, "media").apply { mkdirs() }
    private val settings = context.getSharedPreferences("app", Context.MODE_PRIVATE)

    fun list(): List<PcImage> = images.listFiles { f -> !f.name.startsWith(".") && File(f, "machine.json").isFile }
        .orEmpty().map(::PcImage).sortedBy { it.name.lowercase() }
    fun find(folder: String): PcImage? = File(images, File(folder).name).takeIf { folder.isNotEmpty() && File(it, "machine.json").isFile }?.let(::PcImage)

    /** The image that starts together with the app, or empty. */
    var startWithApp: String
        get() = settings.getString("start", "")!!
        set(v) = settings.edit().putString("start", v).apply()
    var freedosInstalled: Boolean
        get() = settings.getBoolean("freedos", false)
        set(v) = settings.edit().putBoolean("freedos", v).apply()

    // --- media

    fun mediaFiles(drive: String): List<File> = media.listFiles { f -> !f.name.startsWith(".") && isMedium(f, drive) }.orEmpty().sortedBy { it.name.lowercase() }
    fun medium(name: String): File? = File(media, File(name).name).takeIf { name.isNotEmpty() && it.isFile }
    private fun isMedium(f: File, drive: String) = !f.name.endsWith(".changes") && kind(f, f.name) == drive
    private fun kind(f: File, name: String) = when {
        f.length() in FLOPPY_SIZES -> "floppy"
        name.endsWith(".iso", ignoreCase = true) || isCd(f) -> "cd"
        else -> "usb"
    }
    private fun isCd(f: File) = f.length() > 0x8800 && RandomAccessFile(f, "r").use { it.seek(0x8001); val b = ByteArray(5); it.readFully(b); String(b, Charsets.US_ASCII) == "CD001" }

    /** Copies the image of a CD, a floppy or a USB stick into the app and returns its file name. */
    fun addMedium(drive: String, name: String, from: InputStream, progress: Progress): String {
        val temporary = File(media, ".new-${System.nanoTime()}")
        try {
            copySparse(from, temporary, progress)
            val kind = kind(temporary, name)
            if (kind != drive) throw IOException(when (drive) {
                "floppy" -> "This is not a floppy disk image. Its size must be 360 KB, 720 KB, 1.2 MB, 1.44 MB or 2.88 MB."
                "cd" -> if (kind == "floppy") "This looks like a floppy disk, not like a CD." else "This is not an ISO image. Other CD formats don't work yet."
                else -> "This is the image of a ${if (kind == "cd") "CD" else "floppy disk"}, not of a USB stick."
            })
            if (temporary.length() == 0L || temporary.length() % (if (drive == "cd") 2048 else 512) != 0L) throw IOException("This file is not complete, or not a plain image.")
            val clean = name.replace(Regex("[^A-Za-z0-9._ ()-]"), "_").trimStart('.').ifEmpty { "disk" }
            val file = free { n -> File(media, if (n == 1) clean else "${clean.substringBeforeLast('.')}-$n.${clean.substringAfterLast('.')}") }
            if (!temporary.renameTo(file)) throw IOException("can't write ${file.name}")
            return file.name
        } finally {
            temporary.delete()
        }
    }

    // --- images

    /** Unpacked, but not in the list yet: what is missing has to be asked first. */
    class Imported(val folder: File, val suggestedName: String, val hasSettings: Boolean)

    fun importFile(name: String, from: InputStream, progress: Progress): Imported {
        val folder = temporaryFolder()
        try {
            val buffered = from.buffered(1 shl 16)
            buffered.mark(4)
            val zip = buffered.read() == 'P'.code && buffered.read() == 'K'.code
            buffered.reset()
            if (zip) unzip(ZipInputStream(buffered), folder, progress) else copySparse(buffered, File(folder, "disk.img"), progress)
            val disk = File(folder, "disk.img")
            if (!disk.isFile || disk.length() < 512) throw IOException(if (zip) "There is no disk.img in this file." else "This is not a disk image.")
            if (!zip && !looksLikeDisk(disk)) throw IOException("This is not a plain disk image. It has no boot sector.")
            return Imported(folder, name.substringBeforeLast('.'), File(folder, "machine.json").isFile)
        } catch (e: Throwable) {
            folder.deleteRecursively()
            throw e
        }
    }
    private fun unzip(zip: ZipInputStream, folder: File, progress: Progress) {
        while (true) {
            val entry = zip.nextEntry ?: break
            // Only these files, whatever folder they are in. This also keeps out names like ../../something.
            when (val name = entry.name.substringAfterLast('/').substringAfterLast('\\')) {
                "disk.img", "changes.emu" -> copySparse(zip, File(folder, name), progress)
                "machine.json", "screen.png" -> File(folder, name).writeBytes(zip.readNBytesLimited(4 shl 20))
            }
        }
    }
    private fun InputStream.readNBytesLimited(limit: Int): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(1 shl 16)
        while (true) {
            val n = read(buffer)
            if (n < 0) return out.toByteArray()
            out.write(buffer, 0, n)
            if (out.size() > limit) throw IOException("a small file in the archive is too large")
        }
    }
    private fun looksLikeDisk(f: File) = RandomAccessFile(f, "r").use { it.seek(510); it.read() == 0x55 && it.read() == 0xAA }

    /** Puts an imported image into the list. */
    fun accept(i: Imported, name: String?, system: String?): PcImage {
        if (!i.hasSettings) File(i.folder, "machine.json").writeText(hardwareFor(system ?: "other").put("name", name ?: i.suggestedName).toString(2))
        val image = PcImage(i.folder)
        image.second = ""  // these belong to the phone the image comes from
        image.cd = ""
        image.floppy = ""
        image.stick = ""
        image.microphone = false
        image.camera = "off"
        image.save()
        return publish(i.folder, image.name)
    }
    fun drop(i: Imported) { i.folder.deleteRecursively() }

    /** With a CD to install from, the PC starts from it. Such CDs offer to go on with the hard disk, so it can stay in the drive. */
    fun create(name: String, system: String, megabytes: Int, cd: String = ""): PcImage {
        val folder = temporaryFolder()
        Native.createDisk(File(folder, "disk.img").path, megabytes.toLong() shl 20)?.let { folder.deleteRecursively(); throw IOException(it) }
        File(folder, "machine.json").writeText(hardwareFor(system).put("name", name).put("boot", if (cd.isEmpty()) "cda" else "dca").put("cd", cd).toString(2))
        return publish(folder, name)
    }
    /** Windows 2000 and XP get a newer PC than the others, see core/machine/machine.h. */
    private fun hardwareFor(system: String): JSONObject {
        val newer = system in NEWER
        return JSONObject().put("system", system).put("profile", if (newer) "nt" else "win98").put("disk", "disk.img")
            .put("ram_mb", if (newer) 512 else if (system == "freedos") 64 else 128).put("video", "cirrus").put("sound", if (newer) "ac97" else "sb16").put("usb", "uhci")
    }

    fun duplicate(image: PcImage, progress: Progress): PcImage {
        settle(image)
        val folder = temporaryFolder()
        try {
            val files = listOf(image.disk, image.changes, image.preview).filter { it.isFile }
            progress.total = files.sumOf { it.length() }
            for (f in files) f.inputStream().use { copySparse(it, File(folder, f.name), progress) }
            File(image.folder, "machine.json").copyTo(File(folder, "machine.json"))
            val copy = PcImage(folder)
            copy.name = "${image.name} (copy)"
            copy.save()
            return publish(folder, copy.name)
        } catch (e: Throwable) {
            folder.deleteRecursively()
            throw e
        }
    }

    /** One .zip with everything except the paused session, which only fits this phone's files. */
    fun export(image: PcImage, to: OutputStream, progress: Progress) {
        settle(image)
        val files = listOf(File(image.folder, "machine.json"), image.disk, image.changes, image.preview).filter { it.isFile }
        progress.total = files.sumOf { it.length() }
        ZipOutputStream(to.buffered(1 shl 16)).use { zip ->
            zip.setLevel(Deflater.BEST_SPEED)
            val buffer = ByteArray(1 shl 16)
            for (f in files) {
                zip.putNextEntry(ZipEntry(f.name))
                f.inputStream().use { from ->
                    while (true) {
                        val n = from.read(buffer)
                        if (n < 0) break
                        zip.write(buffer, 0, n)
                        progress.step(n)
                    }
                }
                zip.closeEntry()
            }
        }
    }

    /** Back to the original disk. */
    fun reset(image: PcImage) {
        settle(image)
        image.forgetSession()
        image.preview.delete()
        if (image.changes.exists() && !image.changes.delete()) throw IOException("can't delete ${image.changes.name}")
    }

    fun delete(image: PcImage) {
        settle(image, damagedIsFine = true)
        for (other in list()) if (other.second == image.folder.name) { other.second = ""; other.save(); other.forgetSession() }
        if (startWithApp == image.folder.name) startWithApp = ""
        val doomed = File(images, ".deleted-${System.nanoTime()}")
        if (!image.folder.renameTo(doomed)) throw IOException("can't delete ${image.folder.name}")
        doomed.deleteRecursively()
    }

    /** Removes what an interrupted operation left behind. Only once after the start of the app, when no operation is running yet. */
    fun cleanUp() {
        if (cleaned) return
        cleaned = true
        for (folder in listOf(images, media)) folder.listFiles { f -> f.name.startsWith(".") }?.forEach { it.deleteRecursively() }
    }

    fun freeSpace() = root.usableSpace

    // Checks that nothing uses the disk, and brings everything the guest wrote to the storage.
    private fun settle(image: PcImage, damagedIsFine: Boolean = false) {
        val problem = Native.checkDisk(image.folder.path) ?: return
        if (!damagedIsFine || "in use" in problem) throw IOException(problem)
    }
    private fun temporaryFolder() = File(images, ".new-${System.nanoTime()}").apply { if (!mkdirs()) throw IOException("can't create a folder") }
    private fun publish(folder: File, name: String): PcImage {
        val base = name.lowercase().replace(Regex("[^a-z0-9]+"), "-").trim('-').take(40).ifEmpty { "pc" }
        val target = free { n -> File(images, if (n == 1) base else "$base-$n") }
        if (!folder.renameTo(target)) throw IOException("can't create ${target.name}")
        return PcImage(target)
    }
    private fun free(file: (Int) -> File) = generateSequence(1) { it + 1 }.map(file).first { !it.exists() }

    companion object {
        private var cleaned = false
        val FLOPPY_SIZES = setOf(368640L, 737280L, 1228800L, 1474560L, 2949120L)
        /** Systems that need the PC with a Pentium III and ACPI, and a larger disk. */
        val NEWER = setOf("win2000", "winxp")
        val SYSTEMS = linkedMapOf("freedos" to "DOS", "win98" to "Windows 98", "win2000" to "Windows 2000", "winxp" to "Windows XP", "other" to "Other")

        /** Copies without writing blocks of zeros, so that empty parts of a disk take no space. */
        fun copySparse(from: InputStream, to: File, progress: Progress) {
            val block = ByteArray(1 shl 16)
            RandomAccessFile(to, "rw").use { out ->
                var at = 0L
                while (true) {
                    var n = 0
                    while (n < block.size) {
                        val k = from.read(block, n, block.size - n)
                        if (k < 0) break
                        n += k
                    }
                    if (n == 0) break
                    if (!block.isZero(n)) { out.seek(at); out.write(block, 0, n) }
                    at += n
                    progress.step(n)
                    if (n < block.size) break
                }
                out.setLength(at)
                out.fd.sync()
            }
        }
        private fun ByteArray.isZero(n: Int): Boolean {
            for (i in 0 until n) if (this[i].toInt() != 0) return false
            return true
        }
    }
}
