package org.emu386.app

/** Speed tests from M0, see host/android/speedtest.cpp. Both return JSON. */
object SpeedTest {
    init { System.loadLibrary("emu386") }

    external fun device(): String
    external fun jitMemory(): String
    external fun bench(seconds: Double): String
    external fun pinToFastestCore(): Boolean
}
