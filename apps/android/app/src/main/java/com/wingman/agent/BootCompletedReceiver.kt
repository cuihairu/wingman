package com.wingman.agent

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log

/**
 * A3 boot auto-start (docs/android-agent-design.md §7):
 * BOOT_COMPLETED (device boot) and MY_PACKAGE_REPLACED (after an update install) start the
 * foreground service when the user switch is on (off by default, explicitly enabled;
 * [BootStartGate.DEFAULT_ENABLED] is the single source of truth) and a server address is
 * configured. Both actions are on the system's background FGS start exemption list
 * (startForegroundService is also allowed on API 31+).
 *
 * An explicit start (boot/update = fresh user intent) also clears the crash backoff streak.
 * The receiver stays thin: the gating decision lives in [BootStartGate] (pure logic, directly
 * unit-testable).
 */
class BootCompletedReceiver : BroadcastReceiver() {

    override fun onReceive(context: Context, intent: Intent) {
        val action = intent.action ?: return
        if (action != Intent.ACTION_BOOT_COMPLETED &&
            action != Intent.ACTION_MY_PACKAGE_REPLACED
        ) return

        val prefs = context.getSharedPreferences(AgentPrefs.NAME, Context.MODE_PRIVATE)
        val enabled = prefs.getBoolean(AgentPrefs.KEY_AUTO_START_ON_BOOT, BootStartGate.DEFAULT_ENABLED)
        val serverIp = prefs.getString(AgentPrefs.KEY_SERVER_IP, null)
        if (!BootStartGate.shouldAutoStart(enabled, serverIp)) {
            Log.i(TAG, "boot auto-start skipped (enabled=$enabled serverIp=$serverIp)")
            return
        }

        CrashRestartHandler.clearCrashState(context)
        val start = Intent(context, WingmanService::class.java)
            .setAction(WingmanService.ACTION_START)
        try {
            context.startForegroundService(start)
            Log.i(TAG, "boot auto-start triggered")
        } catch (e: Exception) {
            // Defensive: the exemption list should never reject; log honestly if it does
            Log.w(TAG, "boot auto-start rejected", e)
        }
    }

    companion object {
        private const val TAG = "BootCompleted"
    }
}
