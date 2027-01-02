package org.emu386.app

/** Calls into the C++ core, see host/android/jni.cpp. Functions that return an error return null if all went well. */
object Native {
    init { System.loadLibrary("emu386") }

    /** `options` is JSON: folder, second, cd, floppy, stick, state (paths, all but the first optional), time, mips, interpret (1: without the compiler). */
    external fun start(options: String, bios: ByteArray, vgaBios: ByteArray): String?
    external fun stop()
    external fun pause(on: Boolean)
    external fun reset()
    /** The power button of a PC with ACPI. */
    external fun powerButton()
    external fun key(code: Int, down: Boolean)
    external fun mouse(dx: Int, dy: Int, wheel: Int, buttons: Int)
    /** The PC has a driver for the USB tablet, so `point` works. */
    external fun pointerReady(): Boolean
    /** Puts the pointer to a place: 0 to 0x7FFF from the left and the top of the picture. Wheel: up is positive. */
    external fun point(x: Int, y: Int, wheel: Int, buttons: Int)
    /** drive: "cd", "floppy" or "usb" (a stick), path: empty to take the medium out. */
    external fun insert(drive: String, path: String): String?
    external fun saveState(path: String, note: String): String?
    external fun stateNote(path: String): String?
    external fun status(): String?
    external fun screenshot(path: String): Boolean
    external fun screenText(): String?

    external fun createDisk(path: String, size: Long): String?
    external fun checkDisk(folder: String): String?
    external fun flatten(folder: String, path: String): String?

    /** Changes with every new picture. */
    external fun newestPicture(): Long
    // Only on an OpenGL thread
    external fun screenCreate()
    external fun screenDraw(width: Int, height: Int)
}
