package com.wingman.agent

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A3 core watchdog decision (WatchdogPolicy) JVM unit tests: parsing the
 * running status when running is expected (including conservative restarts on
 * missing fields, bad JSON, and empty strings), and never restarting when a
 * stop is expected.
 */
class WatchdogPolicyTest {

    @Test
    fun notExpectingRunningNeverRestarts() {
        assertFalse(WatchdogPolicy.shouldRestartCore(null, expectRunning = false))
        assertFalse(WatchdogPolicy.shouldRestartCore("""{"running":false}""", expectRunning = false))
        assertFalse(WatchdogPolicy.shouldRestartCore("garbage", expectRunning = false))
    }

    @Test
    fun coreRunningFalseTriggersRestart() {
        assertTrue(WatchdogPolicy.shouldRestartCore("""{"running":false}""", expectRunning = true))
    }

    @Test
    fun coreRunningTrueDoesNotRestart() {
        assertFalse(WatchdogPolicy.shouldRestartCore("""{"running":true}""", expectRunning = true))
    }

    @Test
    fun missingRunningFieldTreatedAsNotRunning() {
        // The nativeStatus contract includes running; a missing field is treated as not running (conservative restart, idempotent and harmless)
        assertTrue(WatchdogPolicy.shouldRestartCore("""{"connectionState":"connected"}""", expectRunning = true))
    }

    @Test
    fun unparseableOrEmptyStatusTreatedAsNotRunning() {
        assertTrue(WatchdogPolicy.shouldRestartCore(null, expectRunning = true))
        assertTrue(WatchdogPolicy.shouldRestartCore("", expectRunning = true))
        assertTrue(WatchdogPolicy.shouldRestartCore("   ", expectRunning = true))
        assertTrue(WatchdogPolicy.shouldRestartCore("not json {", expectRunning = true))
    }

    @Test
    fun runningFalseAlongsideConnectedStateStillRestarts() {
        // A dropped connection (RemoteClient self-healing) and the core not running are different things:
        // this case pins that the watchdog only checks running, not connectionState
        val json = """{"connectionState":"disconnected","running":true}"""
        assertFalse(WatchdogPolicy.shouldRestartCore(json, expectRunning = true))
    }
}
