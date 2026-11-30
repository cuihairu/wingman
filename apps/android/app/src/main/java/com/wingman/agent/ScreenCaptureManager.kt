package com.wingman.agent

import android.content.Context
import android.content.Intent
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.ImageReader
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Handler
import android.os.HandlerThread
import android.util.Log

/**
 * Screen capture manager (A2, docs/android-agent-design.md §5.6).
 *
 * MediaProjection + VirtualDisplay + ImageReader (RGBA_8888):
 *  - Frames are pushed: onImageAvailable (handler thread) uses acquireLatestImage to grab the
 *    newest frame, copies the plane bytes, closes immediately, then pushes to the C++ cache
 *    via JNI (the Image never outlives this class, avoiding cross-thread retention);
 *  - When the projection stops (user stop / system revoke), resources are released
 *    automatically and idempotently.
 *
 * Timing constraint (API 34): the caller must already have called startForeground with the
 * mediaProjection type (guaranteed by the WingmanService ACTION_START_CAPTURE branch),
 * otherwise getMediaProjection throws SecurityException.
 */
class ScreenCaptureManager(private val context: Context) {

    companion object {
        private const val TAG = "ScreenCapture"
        private const val VIRTUAL_DISPLAY_NAME = "wingman-capture"
    }

    private var projection: MediaProjection? = null
    private var virtualDisplay: VirtualDisplay? = null
    private var imageReader: ImageReader? = null
    private var readerThread: HandlerThread? = null
    private val stopLock = Any()

    /** Whether screen capture is ready (authorized + VirtualDisplay established). */
    var isActive: Boolean = false
        private set

    /** Starts capture with the user's consent-callback result. Returns false on failure (denied / exception). */
    fun start(resultCode: Int, data: Intent): Boolean {
        synchronized(stopLock) {
            if (isActive) {
                return true
            }
            val manager = context.getSystemService(
                Context.MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
            val projection = try {
                manager.getMediaProjection(resultCode, data)
            } catch (e: Exception) {
                Log.e(TAG, "getMediaProjection failed", e)
                return false
            } ?: return false
            this.projection = projection

            val metrics = context.resources.displayMetrics
            val width = metrics.widthPixels
            val height = metrics.heightPixels
            val dpi = metrics.densityDpi

            readerThread = HandlerThread("wingman-capture").apply { start() }
            val handler = Handler(readerThread!!.looper)

            val reader = ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 2)
            reader.setOnImageAvailableListener({ r ->
                // Only care about the newest frame: acquireLatestImage drops backed-up older frames
                val image = r.acquireLatestImage() ?: return@setOnImageAvailableListener
                try {
                    val plane = image.planes[0]
                    val rowStride = plane.rowStride
                    val bytes = ByteArray(rowStride * image.height)
                    plane.buffer.get(bytes)
                    WingmanJni.nativeOnFrame(bytes, image.width, image.height, rowStride)
                } catch (e: Exception) {
                    Log.w(TAG, "frame copy failed", e)
                } finally {
                    image.close()
                }
            }, handler)

            projection.registerCallback(object : MediaProjection.Callback() {
                override fun onStop() {
                    // Stopped from the user/system side: release and keep state consistent (do not call projection.stop)
                    releaseInternal(callProjectionStop = false)
                }
            }, handler)

            virtualDisplay = projection.createVirtualDisplay(
                VIRTUAL_DISPLAY_NAME, width, height, dpi,
                DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
                reader.surface, null, handler)
            imageReader = reader
            isActive = true
            Log.i(TAG, "capture started ${width}x${height}")
            return true
        }
    }

    /** Stops and releases all resources (idempotent; called when WingmanService stops/is destroyed). */
    fun stop() {
        synchronized(stopLock) {
            releaseInternal(callProjectionStop = true)
        }
    }

    private fun releaseInternal(callProjectionStop: Boolean) {
        if (!isActive && virtualDisplay == null && projection == null) {
            return
        }
        isActive = false
        try {
            virtualDisplay?.release()
        } catch (e: Exception) {
            Log.w(TAG, "virtual display release", e)
        }
        virtualDisplay = null
        try {
            imageReader?.close()
        } catch (e: Exception) {
            Log.w(TAG, "image reader close", e)
        }
        imageReader = null
        try {
            if (callProjectionStop) {
                projection?.stop()
            } else {
                // Projection already stopped: only the callback reference needs releasing
            }
        } finally {
            projection = null
            readerThread?.quitSafely()
            readerThread = null
        }
        Log.i(TAG, "capture released")
    }
}
