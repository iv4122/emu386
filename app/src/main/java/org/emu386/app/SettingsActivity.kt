package org.emu386.app

import android.app.ActivityManager
import android.os.Bundle
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Toast
import org.emu386.app.Ui.choose
import org.emu386.app.Ui.column
import org.emu386.app.Ui.confirm
import org.emu386.app.Ui.dialog
import org.emu386.app.Ui.dp
import org.emu386.app.Ui.iconButton
import org.emu386.app.Ui.label
import org.emu386.app.Ui.padForSystemBars
import org.emu386.app.Ui.row
import org.emu386.app.Ui.size
import org.emu386.app.Ui.surface

/** The hardware of one PC. */
class SettingsActivity : BaseActivity() {
    private lateinit var image: PcImage
    private lateinit var rows: LinearLayout

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        image = library.find(intent.getStringExtra(MachineActivity.FOLDER) ?: "") ?: return finish()
        rows = column { setPadding(dp(16), dp(4), dp(16), dp(24)) }
        val page = column {
            setBackgroundColor(Ui.BACK)
            addView(row {
                setPadding(dp(8), dp(12), dp(8), dp(8))
                addView(iconButton(R.drawable.ic_back, "Back") { finish() }, size(dp(48), dp(48)))
                addView(label("Settings", 22f, bold = true).apply { setPadding(dp(8), 0, 0, 0) })
            })
            addView(ScrollView(context).apply { addView(rows) }, size(-1, 0, 1f))
        }
        setContentView(page)
        page.padForSystemBars()
        show()
    }

    private fun show() {
        rows.removeAllViews()
        fun line(title: String, value: String, action: () -> Unit) = rows.addView(column {
            background = surface()
            setPadding(dp(16), dp(12), dp(16), dp(12))
            addView(label(title, 13f, Ui.SOFT))
            addView(label(value, 17f))
            setOnClickListener { action() }
        }, size(-1, -2).apply { topMargin = dp(8) })

        line("Name", image.name) {
            val text = EditText(this).apply { setText(image.name) }
            dialog("Name").setView(row { setPadding(dp(24), 0, dp(24), 0); addView(text, size(-1, -2)) }).setNegativeButton("Cancel", null)
                .setPositiveButton("OK") { _, _ -> text.text.toString().trim().let { if (it.isNotEmpty()) change { image.name = it } } }.show()
        }
        val systems = Library.SYSTEMS.toList()
        line("System", Library.SYSTEMS[image.system] ?: "Other") { choose("System", systems.map { it.second }, systems.indexOfFirst { it.first == image.system }) { change { image.system = systems[it].first } } }
        line("Kind of PC", KINDS[image.profile] ?: image.profile) { Toast.makeText(this, "This is fixed when the PC is created, because Windows is installed for it.", Toast.LENGTH_LONG).show() }
        line("Memory", "${image.ramMb} MB") {
            val phone = ActivityManager.MemoryInfo().also(getSystemService(ActivityManager::class.java)::getMemoryInfo).totalMem shr 20
            val sizes = MEMORY.filter { it <= phone / 4 }
            choose("Memory", sizes.map { "$it MB" }, sizes.indexOf(image.ramMb)) { hardware { image.ramMb = sizes[it] } }
        }
        fun card(title: String, cards: List<Pair<String, String>>, now: String, set: (String) -> Unit) =
            line(title, cards.firstOrNull { it.first == now }?.second ?: now) { choose(title, cards.map { it.second }, cards.indexOfFirst { it.first == now }) { hardware { set(cards[it].first) } } }
        card("Graphics card", VIDEO, image.video) { image.video = it }
        card("Sound card", SOUND, image.sound) { image.sound = it }
        if (image.sound != "none") line("Microphone", MICROPHONE[if (image.microphone) 1 else 0]) {
            choose("Microphone", MICROPHONE, if (image.microphone) 1 else 0) { n ->
                if (n == 0) change { image.microphone = false } else askForMicrophone { allowed -> change { image.microphone = allowed } }
            }
        }
        card("Network", NETWORK, image.network) { image.network = it }
        card("USB", USB, image.usb) { image.usb = it }
        if (image.usb != "none") line("Touch", TOUCH.firstOrNull { it.first == image.touch }?.second ?: image.touch) {
            choose("Touch", TOUCH.map { it.second }, TOUCH.indexOfFirst { it.first == image.touch }) { change { image.touch = TOUCH[it].first } }
        }
        if (image.usb != "none" && image.profile == "nt") line("Camera, for Windows XP", CAMERA.firstOrNull { it.first == image.camera }?.second ?: image.camera) { chooseCamera(image) { change { image.camera = it } } }
        line("Speed", SPEEDS.firstOrNull { it.first == image.mips }?.second ?: "${image.mips} million instructions/s") {
            choose("Speed", SPEEDS.map { it.second }, SPEEDS.indexOfFirst { it.first == image.mips }) { change { image.mips = SPEEDS[it].first } }
        }
        line("Processor", PROCESSOR[if (image.interpret) 1 else 0]) {
            choose("Processor", PROCESSOR, if (image.interpret) 1 else 0) { change { image.interpret = it == 1 } }
        }
        line("Start from", BOOT.firstOrNull { it.first == image.boot }?.second ?: image.boot) {
            choose("Start from", BOOT.map { it.second }, BOOT.indexOfFirst { it.first == image.boot }) { change { image.boot = BOOT[it].first } }
        }
        line("CD drive", image.cd.ifEmpty { "Empty" }) { chooseMedium("cd", image) { hardware { image.cd = it } } }
        line("Floppy drive A:", image.floppy.ifEmpty { "Empty" }) { chooseMedium("floppy", image) { hardware { image.floppy = it } } }
        if (image.usb != "none") line("USB stick", image.stick.ifEmpty { "None" }) { chooseMedium("usb", image) { hardware { image.stick = it } } }
        val others = library.list().filter { it.folder != image.folder }
        line("Second hard disk", library.find(image.second)?.name ?: "None") {
            choose("Second hard disk", listOf("None") + others.map { it.name }, others.indexOfFirst { it.folder.name == image.second } + 1) { n -> hardware { image.second = if (n == 0) "" else others[n - 1].folder.name } }
        }
    }

    private fun change(how: () -> Unit) { how(); image.save(); show() }

    /** A paused session only fits the hardware it was started with. */
    private fun hardware(how: () -> Unit) {
        if (!image.state.exists()) return change(how)
        confirm("Change the hardware of a paused PC?", "The paused session is lost, like after a power cut.", "Change") { change { how(); image.forgetSession() } }
    }

    private companion object {
        val MEMORY = listOf(4, 8, 16, 32, 64, 128, 256, 512, 1024)
        val VIDEO = listOf("cirrus" to "Cirrus Logic GD5446, up to 1024x768 in color", "vga" to "VGA, 640x480 with 16 colors")
        val KINDS = mapOf("win98" to "Pentium, for Windows 98 and DOS", "nt" to "Pentium III with ACPI, for Windows 2000 and XP")
        val SOUND = listOf("sb16" to "Sound Blaster 16, for Windows 98 and DOS", "ac97" to "Intel AC'97, for Windows 2000 and XP", "none" to "None, only the PC speaker")
        val MICROPHONE = listOf("Off: the PC records silence", "On: this phone's microphone, only while the PC records")
        val NETWORK = listOf("none" to "Off", "rtl8029" to "On: Realtek RTL8029, goes through this phone's connection")
        val USB = listOf("uhci" to "On: exact touches and a USB stick", "none" to "Off")
        val TOUCH = listOf("direct" to "The pointer goes to the finger", "touchpad" to "Like the touchpad of a laptop")
        val SPEEDS = listOf(0 to "As fast as this phone can", 5 to "5 million instructions/s, like a 386", 20 to "20 million instructions/s, like a 486", 50 to "50 million instructions/s")
        val PROCESSOR = listOf("Compiler (fast)", "Interpreter (slow, to compare if something goes wrong)")
        val BOOT = listOf("cda" to "Hard disk, then CD, then floppy", "dca" to "CD, then hard disk", "acd" to "Floppy, then hard disk")
    }
}
