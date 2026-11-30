package com.wingman.agent

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.SharedPreferences
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.Log
import androidx.core.app.ServiceCompat
import org.json.JSONObject

/**
 * Foreground service (A1, docs/android-agent-design.md §5.4; A2 screen-capture
 * extension §5.6): hosts the C++ core lifecycle and screen capture.
 *
 * Three keep-alive layers (A3, §7):
 * - foreground service priority + START_STICKY (system-guaranteed restart path;
 *   a null intent goes through startCore to rebuild the link, config from
 *   persisted prefs);
 * - accelerated crash restart: CrashRestartHandler (process level) +
 *   CrashAlarmReceiver, with exponential backoff and a cap for giving up on a
 *   crash streak; this service is only revived when it was actually running;
 * - core watchdog: when the service is alive but the C++ core is not running
 *   (nativeStart failure / core exited abnormally), periodically re-issuing
 *   nativeStart (idempotent). Network disconnection is out of the watchdog's
 *   scope — RemoteClient has its own exponential-backoff reconnect and outbox
 *   flush.
 *
 * A2 hard timing constraint (API 34): the ACTION_START_CAPTURE branch must call
 * startForeground with the mediaProjection type before getMediaProjection +
 * createVirtualDisplay, or a SecurityException is thrown. The reverse constraint
 * also holds: calling startForeground with the mediaProjection type without
 * screen-capture consent (the user did not complete the createScreenCaptureIntent
 * consent flow) also throws SecurityException — core-only startup carries only
 * the dataSync type (fix verified on an API 34 emulator on 2026-09-30).
 */
class WingmanService : Service() {

    companion object {
        const val ACTION_START = "com.wingman.agent.action.START"
        const val ACTION_STOP = "com.wingman.agent.action.STOP"
        const val ACTION_START_CAPTURE = "com.wingman.agent.action.START_CAPTURE"
        const val ACTION_STOP_CAPTURE = "com.wingman.agent.action.STOP_CAPTURE"
        const val EXTRA_RESULT_CODE = "resultCode"
        const val EXTRA_RESULT_DATA = "resultData"

        /** Carried on the crash-alarm restart path: do not clear the crash-backoff streak on startup (unlike user/boot starts). */
        const val EXTRA_FROM_CRASH_RESTART = "fromCrashRestart"
        private const val CHANNEL_ID = "wingman_agent"
        private const val NOTIFICATION_ID = 1
        private const val TAG = "WingmanService"
        private const val WATCHDOG_INTERVAL_MS = 30_000L
    }

    private lateinit var prefs: SharedPreferences
    // serverToken uses the Keystore-encrypted store (A3-P2; SecretStores.tokenStore
    // performs a one-time migration of the legacy plaintext key during assembly)
    private lateinit var tokenStore: SecretStore
    private var captureManager: ScreenCaptureManager? = null
    private val watchdogHandler = Handler(Looper.getMainLooper())

    @Volatile
    private var expectCoreRunning = false

    // Watchdog (A3 disconnect / in-process self-heal): when the service expects the
    // core to be running but nativeStatus says otherwise, re-issue startCore;
    // decision logic lives in WatchdogPolicy (pure logic, unit-tested directly)
    private val coreWatchdog = object : Runnable {
        override fun run() {
            if (!expectCoreRunning) return
            val status = runCatching { WingmanJni.nativeStatus() }.getOrNull()
            if (WatchdogPolicy.shouldRestartCore(status, expectCoreRunning)) {
                Log.w(TAG, "core not running while service expects it; re-invoking nativeStart")
                startCore()
            }
            watchdogHandler.postDelayed(this, WATCHDOG_INTERVAL_MS)
        }
    }


    override fun onCreate() {
        super.onCreate()
        prefs = getSharedPreferences("wingman", MODE_PRIVATE)
        tokenStore = SecretStores.tokenStore(this, prefs)
        createChannel()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                stopCapture()
                stopCore()
                stopSelf()
                return START_NOT_STICKY
            }
            ACTION_START_CAPTURE -> {
                startForegroundWithTypes(mediaProjection = true)
                startCapture(intent)
            }
            ACTION_STOP_CAPTURE -> {
                stopCapture()
            }
            else -> {
                // Core-only startup (A1) has no screen-capture consent: the
                // mediaProjection type is allowed by the system only after the user
                // grants capture (appop project_media); without consent it always
                // crashes with SecurityException — verified on an API 34 emulator.
                // The dataSync type alone is enough to host the core
                startForegroundWithTypes(mediaProjection = false)
                // Explicit starts from the user / boot / system sticky rebuild clear
                // the crash-backoff streak; the crash-alarm path
                // (EXTRA_FROM_CRASH_RESTART) keeps the accumulated backoff
                if (intent?.getBooleanExtra(EXTRA_FROM_CRASH_RESTART, false) != true) {
                    CrashRestartHandler.clearCrashState(this)
                }
                startCore()
            }
        }
        // START_STICKY: after the process is killed, the system restarts it with a
        // null intent and startCore rebuilds the link
        return START_STICKY
    }

    override fun onDestroy() {
        // Ordering constraint: stop capture first (releases VirtualDisplay/frame
        // stream), then stop the C++ core
        stopCapture()
        stopCore()
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    private fun startForegroundWithTypes(mediaProjection: Boolean) {
        val notification = buildNotification()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            // The mediaProjection type is added only on the capture branch (see
            // onStartCommand comment); calling startForeground again when the
            // service is already in the foreground updates the type set in place,
            // so the upgrade path is safe
            var types = ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC
            if (mediaProjection) {
                types = types or ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION
            }
            ServiceCompat.startForeground(this, NOTIFICATION_ID, notification, types)
        } else {
            startForeground(NOTIFICATION_ID, notification)
        }
    }

    private fun startCapture(intent: Intent) {
        @Suppress("DEPRECATION")
        val resultData = intent.getParcelableExtra<Intent>(EXTRA_RESULT_DATA)
        val resultCode = intent.getIntExtra(EXTRA_RESULT_CODE, Int.MIN_VALUE)
        if (resultData == null || resultCode == Int.MIN_VALUE) {
            Log.w(TAG, "startCapture missing consent extras")
            return
        }
        if (captureManager == null) {
            captureManager = ScreenCaptureManager(this)
        }
        captureManager?.start(resultCode, resultData)
    }

    private fun stopCapture() {
        captureManager?.stop()
        captureManager = null
    }

    private fun startCore() {
        // Crash-recovery gate: when the process dies, CrashRestartHandler uses this
        // to decide whether the service was running
        prefs.edit().putBoolean(AgentPrefs.KEY_CORE_RUNNING, true).apply()
        startWatchdog()
        val capabilities = JSONObject().apply {
            put("apiLevel", Build.VERSION.SDK_INT)
            put("abi", Build.SUPPORTED_ABIS.firstOrNull() ?: "unknown")
            put("model", Build.MODEL)
            // A2: injection/capture capability status is reported with registration
            // (visible in the Dashboard)
            put("hasAccessibility", isAccessibilityEnabled())
        }
        val config = JSONObject().apply {
            put("serverIp", prefs.getString("serverIp", "192.168.1.10"))
            put("serverPort", prefs.getInt("serverPort", 8888))
            put("agentId", prefs.getString("agentId", "android-" + Build.MODEL))
            put("hostname", Build.MODEL)
            put("platform", "android")
            put("capabilitiesJson", capabilities.toString())
            // Registration auth token (nullable; required when the server enables
            // auth; read from the Keystore-encrypted store)
            put("authToken", tokenStore.read())
            // challenge-response registration auth (A3-P2; default off = P1 plaintext
            // compatibility)
            put("challengeAuth", prefs.getBoolean(AgentPrefs.KEY_CHALLENGE_AUTH, false))
            // A2: template image root directory (base for resolving relative paths
            // in wingman.vision.findImage)
            put("filesDir", getExternalFilesDir(null)?.absolutePath ?: "")
        }
        val started = WingmanJni.nativeStart(config.toString())
        Log.i(TAG, "nativeStart: $started config=$config")
    }

    private fun stopCore() {
        stopWatchdog()
        prefs.edit().putBoolean(AgentPrefs.KEY_CORE_RUNNING, false).apply()
        WingmanJni.nativeStop()
        Log.i(TAG, "nativeStop")
    }

    private fun startWatchdog() {
        expectCoreRunning = true
        watchdogHandler.removeCallbacks(coreWatchdog)
        watchdogHandler.postDelayed(coreWatchdog, WATCHDOG_INTERVAL_MS)
    }

    private fun stopWatchdog() {
        expectCoreRunning = false
        watchdogHandler.removeCallbacks(coreWatchdog)
    }

    private fun isAccessibilityEnabled(): Boolean {
        val setting = android.provider.Settings.Secure.getString(
            contentResolver, android.provider.Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES)
        return setting?.contains(packageName) == true
    }

    private fun createChannel() {
        val channel = NotificationChannel(
            CHANNEL_ID,
            getString(R.string.notification_channel),
            NotificationManager.IMPORTANCE_LOW,
        )
        getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
    }

    private fun buildNotification(): Notification {
        val pi = android.app.PendingIntent.getActivity(
            this, 0,
            Intent(this, MainActivity::class.java),
            android.app.PendingIntent.FLAG_IMMUTABLE,
        )
        return Notification.Builder(this, CHANNEL_ID)
            .setContentTitle(getString(R.string.notification_title))
            .setContentText(getString(R.string.notification_text))
            .setSmallIcon(android.R.drawable.stat_notify_sync)
            .setContentIntent(pi)
            .setOngoing(true)
            .build()
    }
}
