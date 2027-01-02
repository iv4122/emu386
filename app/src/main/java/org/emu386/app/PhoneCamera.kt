package org.emu386.app

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.content.pm.PackageManager
import android.graphics.ImageFormat
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.media.ImageReader
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.Log
import android.util.Size

/**
 * The phone's camera, for the USB camera of the PC. It is only open while a program in the PC wants pictures and the PC is on the screen.
 * Nothing is kept: each picture goes to the PC or is forgotten. Call all functions on the main thread.
 */
class PhoneCamera(private val activity: Activity) {
    private var open: Opened? = null
    private var notBefore = 0L

    /** Call this often. `side`: "back", "front" or "off". */
    fun look(side: String) {
        val now = open
        if (side == "off" || replaced || !Native.cameraWanted()) return close()
        if (now != null && now.side == side && !now.ended) return now.turn()
        close()
        if (now != null && now.ended) notBefore = SystemClock.uptimeMillis() + 3000  // another app uses it, for example
        if (SystemClock.uptimeMillis() < notBefore || activity.checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return
        open = Opened(side).apply { begin() }
    }
    fun close() {
        open?.end()
        open = null
    }

    private inner class Opened(val side: String) {
        @Volatile var ended = false
            private set
        private val thread = HandlerThread("camera").apply { start() }
        private val handler = Handler(thread.looper)
        private val manager = activity.getSystemService(CameraManager::class.java)
        private var device: CameraDevice? = null  // these three only on the camera's thread
        private var reader: ImageReader? = null
        private var answered = false               // Android has opened the camera or said why not
        private var sensor = 0
        @Volatile private var turn = 0

        /** How far the picture has to be turned clockwise to be upright. Depends on how the user holds the phone. */
        fun turn() {
            @Suppress("DEPRECATION")
            val screen = 90 * ((if (Build.VERSION.SDK_INT >= 30) activity.display else activity.windowManager.defaultDisplay)?.rotation ?: 0)
            turn = (if (side == "front") sensor + screen else sensor - screen + 360) % 360
        }

        @SuppressLint("MissingPermission")  // look() has checked it
        fun begin() {
            try {
                val facing = if (side == "front") CameraCharacteristics.LENS_FACING_FRONT else CameraCharacteristics.LENS_FACING_BACK
                val id = manager.cameraIdList.firstOrNull { manager.getCameraCharacteristics(it).get(CameraCharacteristics.LENS_FACING) == facing } ?: throw IllegalStateException("there is no $side camera")
                val about = manager.getCameraCharacteristics(id)
                sensor = about.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 0
                turn()
                val sizes = about.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)?.getOutputSizes(ImageFormat.YUV_420_888).orEmpty()
                // Twice the largest picture of the PC, so that the average of 2 by 2 pixels makes it less noisy
                val size = sizes.filter { it.width >= 1280 && it.height >= 720 && it.width <= 1920 }.minByOrNull { (if (it.height < 960) 1 shl 24 else 0) + it.width * it.height } ?: Size(640, 480)
                manager.openCamera(id, object : CameraDevice.StateCallback() {
                    private fun answer(camera: CameraDevice, then: () -> Unit) {
                        device = camera
                        answered = true
                        if (ended) tidy() else then()
                    }
                    override fun onOpened(camera: CameraDevice) = answer(camera) { film(camera, size) }
                    override fun onDisconnected(camera: CameraDevice) = answer(camera) { fail("taken away") }
                    override fun onError(camera: CameraDevice, error: Int) = answer(camera) { fail("error $error") }
                }, handler)
            } catch (e: Exception) {
                handler.post { answered = true }  // nobody will call
                fail(e.toString())
            }
        }

        private fun film(camera: CameraDevice, size: Size) {
            try {
                val target = ImageReader.newInstance(size.width, size.height, ImageFormat.YUV_420_888, 2).also { reader = it }
                target.setOnImageAvailableListener({ from ->
                    from.acquireLatestImage()?.use { i ->
                        val (y, u, v) = i.planes
                        if (!ended) Native.cameraPicture(y.buffer, u.buffer, v.buffer, y.rowStride, u.rowStride, u.pixelStride, i.width, i.height, turn)
                    }
                }, handler)
                camera.createCaptureSession(SessionConfiguration(SessionConfiguration.SESSION_REGULAR, listOf(OutputConfiguration(target.surface)), { handler.post(it) }, object : CameraCaptureSession.StateCallback() {
                    override fun onConfigured(session: CameraCaptureSession) {
                        if (ended) return
                        try { session.setRepeatingRequest(camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply { addTarget(target.surface) }.build(), null, handler) } catch (e: Exception) { fail(e.toString()) }
                    }
                    override fun onConfigureFailed(session: CameraCaptureSession) = fail("not configured")
                }))
                Log.i("emu386", "camera: $side, ${size.width}x${size.height}")
            } catch (e: Exception) { fail(e.toString()) }
        }

        private fun fail(why: String) { Log.w("emu386", "camera: $why"); end() }

        @Synchronized fun end() {
            if (ended) return
            ended = true
            handler.post { if (answered) tidy() }  // else as soon as there is an answer: until then there is nothing that could be closed
        }

        private fun tidy() {
            device?.close()  // first of all: it still writes to the reader
            device = null
            reader?.close()
            reader = null
            Native.cameraClosed()
            thread.quitSafely()
        }
    }

    companion object {
        /** For tests: something else makes the pictures, and the phone's camera stays closed. */
        @Volatile var replaced = false
    }
}
