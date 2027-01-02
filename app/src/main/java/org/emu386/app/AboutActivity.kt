package org.emu386.app

import android.os.Bundle
import android.widget.ScrollView
import org.emu386.app.Ui.column
import org.emu386.app.Ui.dp
import org.emu386.app.Ui.iconButton
import org.emu386.app.Ui.label
import org.emu386.app.Ui.padForSystemBars
import org.emu386.app.Ui.row
import org.emu386.app.Ui.size

class AboutActivity : BaseActivity() {
    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        val version = packageManager.getPackageInfo(packageName, 0).versionName
        // Without the line breaks inside paragraphs, which are made for wide screens
        fun asset(name: String) = assets.open("firmware/$name").use { it.readBytes().decodeToString() }.replace("\r", "").replace(Regex("(?<!\n)\n(?!\n) *"), " ").trim()
        val page = column {
            setBackgroundColor(Ui.BACK)
            addView(row {
                setPadding(dp(8), dp(12), dp(8), dp(8))
                addView(iconButton(R.drawable.ic_back, "Back") { finish() }, size(dp(48), dp(48)))
                addView(label("About", 22f, bold = true).apply { setPadding(dp(8), 0, 0, 0) })
            })
            addView(ScrollView(context).apply {
                addView(column {
                    setPadding(dp(20), dp(8), dp(20), dp(24))
                    fun part(title: String, text: String) {
                        addView(label(title, 17f, bold = true).apply { setPadding(0, dp(16), 0, dp(4)) })
                        addView(label(text, 14f, Ui.SOFT).apply { setTextIsSelectable(true) })
                    }
                    part("Emu386 $version", "A PC emulator written from scratch.\nSource code: https://github.com/iv4122/emu386")
                    part("Where your disks are", "In the app's own folder on this phone. If you uninstall the app or clear its storage, Android deletes them too. Export the ones you want to keep.")
                    part("Touch", "If the system in the PC uses the USB pointer, it goes to your finger. Left button: tap. Right button: hold, or tap with two fingers. Drag: move the finger. Wheel: move two fingers up or down.")
                    part("Touch like a touchpad", "For all other systems, or if you choose it in the menu. Move: one finger on the picture. Left button: tap. Right button: tap with two fingers. Drag: tap, then touch again and move. Wheel: move two fingers up or down.")
                    part("Microphone", "Off, unless you switch it on for a PC, in its settings or in the menu while it runs. Even then it is only open while a program in the PC records, and never while the PC is not on the screen. What it hears goes to the PC and nowhere else.")
                    part("Camera", "Off, unless you switch it on for a PC with USB, in its settings or in the menu while it runs. Windows XP knows such a camera: look for USB Video Device in My Computer. The phone's camera is only open while a program in the PC wants pictures, and never while the PC is not on the screen. The pictures go to the PC and nowhere else.")
                    part("FreeDOS", "The FreeDOS disk holds the FreeDOS 1.4 system, free software mostly under the GNU GPL. Source code and licences: https://www.freedos.org")
                    part("SeaBIOS and SeaVGABIOS", "The PC starts with SeaBIOS and SeaVGABIOS, free software under the GNU LGPL, version 3. Source code: https://www.seabios.org. The changes made to them and the settings are part of this app's source code.")
                    part("Licence of SeaBIOS (LGPL)", asset("COPYING.LESSER"))
                    part("GNU General Public License", asset("COPYING"))
                })
            }, size(-1, 0, 1f))
        }
        setContentView(page)
        page.padForSystemBars()
    }
}
