package org.emu386.app

/** Calls into the C++ core. Every function returns JSON text. */
object Native {
    init { System.loadLibrary("emu386") }

    external fun device(): String
    external fun jitMemory(): String
    external fun bench(seconds: Double): String
    external fun pinToFastestCore(): Boolean
}
