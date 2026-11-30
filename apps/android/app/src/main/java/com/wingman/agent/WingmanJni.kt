package com.wingman.agent

import android.accessibilityservice.AccessibilityService

/**
 * JNI declarations (A1, docs/android-agent-design.md §5.3; A2 reverse bridge §5.6).
 *
 * Narrow interface: three lifecycle methods Kotlin -> C++ + three A2 reverse
 * callbacks; implemented in app/src/main/cpp/jni_bridge.cpp, backed by the pure
 * C++ core AndroidAgent. All system-permission and Android-ecosystem work lives in
 * Kotlin; all portable work (communication / scripting / logging / pixel-and-image
 * finding) lives in C++.
 */
object WingmanJni {
    init {
        System.loadLibrary("wingman_agent")
    }

    /** Starts the C++ core (outbound long-lived connection + command dispatch). Idempotently returns true if already running. */
    external fun nativeStart(configJson: String): Boolean

    /** Stops the C++ core (stop scripts -> drop the connection). Idempotent. */
    external fun nativeStop()

    /**
     * Status JSON:
     * {"running":bool,"connected":bool,"connectionState":str,
     *  "script":{"running":bool,"executionId":str}}
     */
    external fun nativeStatus(): String

    // ---------- A2 reverse bridge (Kotlin entry points of the C++ host bridge) ----------

    /**
     * Registers/unregisters the accessibility service bridge (pass this in
     * onServiceConnected, null in onDestroy).
     * Must be called on the main thread (the C++ side does GetObjectClass +
     * GlobalRef + caches method IDs).
     */
    external fun nativeSetInputBridge(service: AccessibilityService?)

    /** Gesture completion callback (GestureResultCallback): seq matches the performGesture return value. */
    external fun nativeOnGestureResult(seq: Int, completed: Boolean)

    /**
     * Screen frame push (ImageReader onImageAvailable, on the handler thread):
     * RGBA_8888 planar bytes (rowStride row padding included); after this call the
     * Image can be closed — the C++ side copies it into its own buffer.
     */
    external fun nativeOnFrame(rgba: ByteArray, width: Int, height: Int, rowStride: Int)
}
