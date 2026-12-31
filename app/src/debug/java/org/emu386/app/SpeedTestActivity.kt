package org.emu386.app

import android.app.Activity
import android.app.ActivityManager
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Typeface
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import java.io.File
import java.util.Locale
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject

/**
 * Speed test from M0, only in debug builds: checks JIT memory, measures interpreter speed and records what the phone offers.
 * From a PC: adb shell am start -n org.emu386.app/.SpeedTestActivity --ei seconds 600
 */
class SpeedTestActivity : Activity() {
    private lateinit var output: TextView
    private lateinit var buttons: List<Button>
    @Volatile private var running = false

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        output = TextView(this).apply {
            typeface = Typeface.MONOSPACE
            textSize = 13f
            setTextIsSelectable(true)
            text = "Quick test: JIT memory and speed, about 15 seconds.\n10-minute test: also shows slowdown from heat.\n"
        }
        buttons = listOf("Quick test" to 0, "10-minute test" to 600).map { (label, seconds) ->
            Button(this).apply { text = label; setOnClickListener { start(seconds) } }
        }
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(32, 32, 32, 32)
            buttons.forEach(::addView)
            addView(output)
        }
        setContentView(ScrollView(this).apply { fitsSystemWindows = true; addView(column) })
        startFromIntent(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        startFromIntent(intent)
    }

    private fun startFromIntent(intent: Intent) {
        if (intent.hasExtra("seconds")) start(intent.getIntExtra("seconds", 0).coerceIn(0, 3600))
    }

    private fun start(longSeconds: Int) {
        if (running) return
        running = true
        buttons.forEach { it.isEnabled = false }
        output.text = ""
        thread(name = "m0-test", priority = Thread.MAX_PRIORITY) {
            try {
                measure(longSeconds)
            } catch (e: Throwable) {
                Log.e(TAG, "test failed", e)
                show("FAILED: $e")
            }
            runOnUiThread { buttons.forEach { it.isEnabled = true } }
            running = false
        }
    }

    private fun measure(longSeconds: Int) {
        val report = JSONObject()
        val phone = phoneInfo()
        val device = JSONObject(SpeedTest.device())
        report.put("phone", phone).put("device", device)
        show("${phone["model"]}, Android ${phone["android"]}, ${phone["ram_mb"]} MB RAM")
        show("OpenGL ES ${phone["gles"]}, Vulkan ${phone["vulkan"]}, USB host ${phone["usb_host"]}")
        show("page size ${device["page_size"]}, fastest core ${device["fastest_core"]}\n")

        val jit = JSONArray(SpeedTest.jitMemory())
        report.put("jit_memory", jit)
        show("JIT memory:")
        for (i in 0 until jit.length()) {
            val m = jit.getJSONObject(i)
            val result = if (m.getBoolean("ok")) String.format(Locale.US, "works, %.1f us per change", m.getDouble("patch_us")) else "refused: ${m["detail"]}"
            show("  ${m["method"]}\n    $result")
        }

        report.put("pinned", SpeedTest.pinToFastestCore())
        val quick = JSONObject(SpeedTest.bench(2.0))
        report.put("mips", quick)
        show("\nSpeed (million instructions/s):")
        show(speedLine(quick))
        if (longSeconds > 0) report.put("long_run", longRun(longSeconds))

        val file = File(getExternalFilesDir(null), "m0-report.json")
        file.writeText(report.toString(2))
        report.toString().chunked(3000).forEachIndexed { i, part -> Log.i(TAG, "REPORT $i $part") }
        show("\nDone. Saved to ${file.path}")
        Log.i(TAG, "DONE")
    }

    private fun longRun(seconds: Int): JSONArray {
        val power = getSystemService(PowerManager::class.java)
        val samples = JSONArray()
        val begin = SystemClock.elapsedRealtime()
        show("\nLong run, $seconds s:")
        while (true) {
            val at = (SystemClock.elapsedRealtime() - begin) / 1000
            if (at >= seconds) break
            // Three modes for 5 s each, so one line about every 15 s.
            val s = JSONObject(SpeedTest.bench(5.0)).put("at", at).put("thermal", power.currentThermalStatus)
            samples.put(s)
            show(String.format(Locale.US, "%4d s  heat %d  ", at, s.getInt("thermal")) + speedLine(s).trim())
        }
        return samples
    }

    private fun speedLine(o: JSONObject) = String.format(
        Locale.US, "  decode %.0f | cached %.0f | JIT model %.0f%s",
        o.getDouble("decode_each_time"), o.getDouble("decoded_cache"), o.getDouble("jit_model"),
        if (o.getBoolean("ok")) "" else "  WRONG RESULT",
    )

    private fun phoneInfo(): JSONObject {
        val am = getSystemService(ActivityManager::class.java)
        val memory = ActivityManager.MemoryInfo().also(am::getMemoryInfo)
        val vulkan = packageManager.systemAvailableFeatures
            .firstOrNull { it.name == PackageManager.FEATURE_VULKAN_HARDWARE_VERSION }?.version
        return JSONObject()
            .put("model", "${Build.MANUFACTURER} ${Build.MODEL}")
            .put("android", Build.VERSION.RELEASE)
            .put("sdk", Build.VERSION.SDK_INT)
            .put("soc", if (Build.VERSION.SDK_INT >= 31) "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}" else Build.HARDWARE)
            .put("abis", Build.SUPPORTED_ABIS.joinToString(","))
            .put("ram_mb", memory.totalMem shr 20)
            .put("gles", am.deviceConfigurationInfo.glEsVersion)
            .put("vulkan", vulkan?.let { "${it shr 22}.${it shr 12 and 0x3FF}" } ?: "none")
            .put("usb_host", packageManager.hasSystemFeature(PackageManager.FEATURE_USB_HOST))
    }

    private fun show(line: String) {
        Log.i(TAG, line)
        runOnUiThread { output.append(line + "\n") }
    }

    private companion object { const val TAG = "EMU386" }
}
