package org.emu386.app

/** Calls into the C++ core, see host/android/jni.cpp. Functions that return an error return null if all went well. */
object Native {
    init { System.loadLibrary("emu386") }

    /** `options` is JSON: folder, second, cd, floppy, state (paths, all but the first optional), time, mips, interpret (1: without the compiler). */
    external fun start(options: String, bios: ByteArray, vgaBios: ByteArray): String?
    external fun stop()
    external fun pause(on: Boolean)
    external fun reset()
    external fun key(code: Int, down: Boolean)
    external fun mouse(dx: Int, dy: Int, wheel: Int, buttons: Int)
    /** drive: "cd" or "floppy", path: empty to take the medium out. */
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
