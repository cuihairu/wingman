package com.wingman.agent

import org.json.JSONObject

/**
 * Decision logic for the A3 disconnect / in-process self-heal watchdog
 * (docs/android-agent-design.md §7).
 *
 * Pure logic, no Android dependency (org.json is a real implementation under JVM
 * unit tests); direct tests in app/src/test.
 *
 * Semantics: when the foreground service expects the C++ core to be running (the
 * user/boot/crash-recovery paths all go through startCore) but nativeStatus reports
 * running != true (or the status cannot be parsed), the watchdog should re-issue
 * nativeStart (idempotent, config from persisted prefs).
 * Network disconnection is out of scope — the C++ RemoteClient has its own
 * exponential-backoff reconnect and outbox flush (covered by agentcore_test); the
 * watchdog only covers "service alive but core not running".
 */
object WatchdogPolicy {

    fun shouldRestartCore(statusJson: String?, expectRunning: Boolean): Boolean {
        if (!expectRunning) return false
        if (statusJson.isNullOrBlank()) return true
        val status = runCatching { JSONObject(statusJson) }.getOrNull() ?: return true
        return !status.optBoolean("running", false)
    }
}
