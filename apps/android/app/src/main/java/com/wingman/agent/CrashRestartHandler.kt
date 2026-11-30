package com.wingman.agent

import android.app.AlarmManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.util.Log

/**
 * A3 crash auto-restart (docs/android-agent-design.md §7): process-level uncaught-exception
 * handler that, before handing over to the system default handler (crash logging / dialog /
 * process termination):
 *
 * 1. Records crash state and summary into prefs (backoff policy input + post-mortem
 *    diagnostics);
 * 2. If the foreground service was running before the crash and the backoff policy has not
 *    given up, schedules one service restart via AlarmManager after the backoff delay
 *    ([CrashAlarmReceiver]).
 *
 * Three-tier fallback relationship: START_STICKY is the system-guaranteed restart path
 * (unaffected by this handler's success or failure); this class's AlarmManager scheduling is
 * the "faster, backoff-capped" acceleration path and is best-effort only — when the device is
 * under background FGS start restrictions (API 31+), startForegroundService may be rejected
 * by the system, in which case START_STICKY takes over.
 *
 * Only restarts when "the service was actually running": if MainActivity crashes while the
 * agent was never started, the agent must not be brought up (state-recovery semantics).
 */
object CrashRestartHandler {

    private const val TAG = "CrashRestart"

    /** Installed by WingmanApplication.onCreate (process-wide, covers the main thread). */
    fun install(context: Context) {
        val appContext = context.applicationContext
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, throwable ->
            try {
                handleCrash(appContext, throwable)
            } catch (t: Throwable) {
                // The crash handler itself must never throw — otherwise it swallows the original crash
                Log.w(TAG, "crash handler failed", t)
            }
            previous?.uncaughtException(thread, throwable)
        }
    }

    /**
     * Explicit starts on the user/boot path clear the crash streak (a fresh user intent =
     * reset backoff). The crash recovery path (CrashAlarmReceiver) does not clear it, keeping
     * the backoff accumulating.
     */
    fun clearCrashState(context: Context) {
        context.getSharedPreferences(AgentPrefs.NAME, Context.MODE_PRIVATE).edit()
            .remove(AgentPrefs.KEY_CRASH_COUNT)
            .remove(AgentPrefs.KEY_CRASH_LAST_AT)
            .remove(AgentPrefs.KEY_CRASH_WINDOW_START)
            .apply()
    }

    private fun handleCrash(context: Context, throwable: Throwable) {
        val prefs = context.getSharedPreferences(AgentPrefs.NAME, Context.MODE_PRIVATE)
        val now = System.currentTimeMillis()
        val prev = readState(prefs)
        val next = RestartPolicy.nextState(prev, now)
        // Read the gate before persisting (the write invalidates the service-running flag)
        val serviceWasRunning = prefs.getBoolean(AgentPrefs.KEY_CORE_RUNNING, false)

        prefs.edit()
            .putInt(AgentPrefs.KEY_CRASH_COUNT, next.crashCount)
            .putLong(AgentPrefs.KEY_CRASH_LAST_AT, now)
            .putLong(AgentPrefs.KEY_CRASH_WINDOW_START, next.windowStartMs)
            .putString(AgentPrefs.KEY_LAST_CRASH_MESSAGE, "${throwable::class.java.simpleName}: ${throwable.message}")
            .putBoolean(AgentPrefs.KEY_CORE_RUNNING, false) // process is dead, service state is void
            .apply()

        if (!serviceWasRunning) {
            Log.w(TAG, "crash while agent service not running; no auto restart")
            return
        }
        if (!RestartPolicy.shouldAutoRestart(next)) {
            Log.w(TAG, "giving up auto restart after ${next.crashCount} crashes in burst")
            return
        }
        scheduleRestart(context, RestartPolicy.restartDelayMs(next))
    }

    private fun readState(prefs: android.content.SharedPreferences): RestartPolicy.CrashState? {
        val count = prefs.getInt(AgentPrefs.KEY_CRASH_COUNT, 0)
        if (count <= 0) return null
        return RestartPolicy.CrashState(
            crashCount = count,
            lastCrashAtMs = prefs.getLong(AgentPrefs.KEY_CRASH_LAST_AT, 0L),
            windowStartMs = prefs.getLong(AgentPrefs.KEY_CRASH_WINDOW_START, 0L),
        )
    }

    private fun scheduleRestart(context: Context, delayMs: Long) {
        val intent = Intent(context, CrashAlarmReceiver::class.java)
            .setAction(CrashAlarmReceiver.ACTION_RESTART)
        // The target is a BroadcastReceiver, so getBroadcast is mandatory — getForegroundService
        // makes the system resolve CrashAlarmReceiver as a service component when the alarm
        // fires, always failing with "Unable to start service ... not found"; the alarm leg had
        // never actually fired since A3 landed (verified with am crash on an API 34 emulator;
        // previously masked by the START_STICKY fallback)
        val pending = PendingIntent.getBroadcast(
            context, CrashAlarmReceiver.REQUEST_CODE, intent,
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val alarmManager = context.getSystemService(AlarmManager::class.java) ?: return
        alarmManager.setAndAllowWhileIdle(
            AlarmManager.RTC_WAKEUP, System.currentTimeMillis() + delayMs, pending)
        Log.w(TAG, "scheduled agent restart in ${delayMs}ms")
    }
}
