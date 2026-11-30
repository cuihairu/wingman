package com.wingman.agent

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.GestureDescription
import android.graphics.Path
import android.os.Handler
import android.os.Looper
import android.view.accessibility.AccessibilityEvent

/**
 * Accessibility injection service (A2 implementation, docs/android-agent-design.md §5.6).
 *
 * Carries the injection half of the platform/android host bridge:
 *  - on onServiceConnected, registers itself into C++ via JNI (nativeSetInputBridge);
 *  - the C++ script thread calls performGesture (JNI CallIntMethod) -> main thread
 *    dispatchGesture -> GestureResultCallback wakes the C++ side wait via
 *    nativeOnGestureResult (seq/promise, timeout fallback on the C++ side).
 *
 * dispatchGesture requires the main thread: when called off the main thread, post
 * to the main Handler.
 * A2 does not consume accessibility events (onAccessibilityEvent stays empty).
 */
class WingmanAccessibilityService : AccessibilityService() {

    private val mainHandler = Handler(Looper.getMainLooper())
    private val gestureSeq = java.util.concurrent.atomic.AtomicInteger(1)

    /** C++ host bridge entry point: returns the gesture seq (unique; the C++ side waits on it for the completion callback). */
    fun performGesture(x1: Int, y1: Int, x2: Int, y2: Int, durationMs: Int): Int {
        val seq = gestureSeq.getAndIncrement()
        if (Looper.myLooper() != Looper.getMainLooper()) {
            // The C++ script thread is the common caller: dispatchGesture requires
            // the main thread, so post it over; on dispatch failure, wake the
            // waiting side with a completed=false callback
            mainHandler.post { dispatchOnMain(seq, x1, y1, x2, y2, durationMs) }
            return seq
        }
        return dispatchOnMain(seq, x1, y1, x2, y2, durationMs)
    }

    private fun dispatchOnMain(seq: Int, x1: Int, y1: Int, x2: Int, y2: Int,
                               durationMs: Int): Int {
        val duration = durationMs.coerceIn(1, 60_000)
        val path = Path().apply {
            moveTo(x1.toFloat(), y1.toFloat())
            if (x1 != x2 || y1 != y2) {
                lineTo(x2.toFloat(), y2.toFloat())
            }
        }
        val stroke = GestureDescription.StrokeDescription(path, 0L, duration.toLong())
        val gesture = GestureDescription.Builder().addStroke(stroke).build()
        val dispatched = dispatchGesture(gesture, object : GestureResultCallback() {
            override fun onCompleted(gestureDescription: GestureDescription?) {
                WingmanJni.nativeOnGestureResult(seq, true)
            }

            override fun onCancelled(gestureDescription: GestureDescription?) {
                WingmanJni.nativeOnGestureResult(seq, false)
            }
        }, mainHandler)
        if (!dispatched) {
            WingmanJni.nativeOnGestureResult(seq, false)
        }
        return seq
    }

    override fun onServiceConnected() {
        super.onServiceConnected()
        WingmanJni.nativeSetInputBridge(this)
    }

    override fun onUnbind(intent: android.content.Intent?): Boolean {
        WingmanJni.nativeSetInputBridge(null)
        return super.onUnbind(intent)
    }

    override fun onDestroy() {
        WingmanJni.nativeSetInputBridge(null)
        super.onDestroy()
    }

    override fun onAccessibilityEvent(event: AccessibilityEvent?) {
        // A2 consumes no events: only the dispatchGesture injection capability is used
    }

    override fun onInterrupt() {
        // System notification that the event stream is gone; unrelated to injection
    }
}
