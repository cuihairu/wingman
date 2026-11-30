package com.wingman.agent

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log

/**
 * Alarm leg of A3 crash auto-restart (docs/android-agent-design.md §7):
 * [CrashRestartHandler] schedules it with a backoff delay at crash time; when it fires, it
 * starts the foreground service with ACTION_START (without clearing the crash streak, so
 * backoff keeps accumulating).
 *
 * Best-effort: under API 31+ background FGS start restrictions, startForegroundService may
 * throw ForegroundServiceStartNotAllowedException — swallowed and logged; the system's
 * START_STICKY path is the fallback.
 */
class CrashAlarmReceiver : BroadcastReceiver() {

    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != ACTION_RESTART) return
        val start = Intent(context, WingmanService::class.java)
            .setAction(WingmanService.ACTION_START)
            .putExtra(WingmanService.EXTRA_FROM_CRASH_RESTART, true)
        try {
            context.startForegroundService(start)
            Log.i(TAG, "crash restart fired")
        } catch (e: Exception) {
            Log.w(TAG, "crash restart rejected by system; relying on START_STICKY", e)
        }
    }

    companion object {
        const val ACTION_RESTART = "com.wingman.agent.action.RESTART_AFTER_CRASH"
        const val REQUEST_CODE = 1001
        private const val TAG = "CrashAlarm"
    }
}
