package com.wingman.agent

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A3 crash backoff policy (RestartPolicy) JVM unit tests: exponential backoff
 * progression, burst merging/splitting inside and outside the window, give-up
 * threshold, and cap/clamp defenses.
 */
class RestartPolicyTest {

    private val t0 = 1_000_000L

    @Test
    fun firstCrashStartsNewBurstWithCountOne() {
        val next = RestartPolicy.nextState(null, t0)
        assertEquals(1, next.crashCount)
        assertEquals(t0, next.lastCrashAtMs)
        assertEquals(t0, next.windowStartMs)
    }

    @Test
    fun crashesWithinWindowAccumulateIntoSameBurst() {
        var state = RestartPolicy.nextState(null, t0)
        // Three crashes in one burst (interval well below the window); windowStart does not drift
        state = RestartPolicy.nextState(state, t0 + 1_000)
        state = RestartPolicy.nextState(state, t0 + 60_000)
        assertEquals(3, state.crashCount)
        assertEquals(t0, state.windowStartMs)
        assertEquals(t0 + 60_000, state.lastCrashAtMs)
    }

    @Test
    fun crashOutsideWindowOpensNewBurst() {
        // Inside the boundary (exactly 1 ms short): still merged into the same burst
        var state = RestartPolicy.nextState(null, t0)
        state = RestartPolicy.nextState(
            state, t0 + RestartPolicy.CRASH_WINDOW_MS - 1)
        assertEquals(2, state.crashCount)
        assertEquals(t0, state.windowStartMs)

        // Outside the boundary: new burst
        state = RestartPolicy.nextState(state, t0 + RestartPolicy.CRASH_WINDOW_MS)
        assertEquals(1, state.crashCount)
        assertEquals(t0 + RestartPolicy.CRASH_WINDOW_MS, state.windowStartMs)
    }

    @Test
    fun delayProgressesExponentiallyAndCapsOut() {
        assertEquals(1_000L, delayForBurstCount(1))
        assertEquals(2_000L, delayForBurstCount(2))
        assertEquals(4_000L, delayForBurstCount(3))
        assertEquals(8_000L, delayForBurstCount(4))
        assertEquals(16_000L, delayForBurstCount(5))
        assertEquals(60_000L, delayForBurstCount(7))   // capped
        assertEquals(60_000L, delayForBurstCount(50))  // defensive: always capped, never overflows
    }

    @Test
    fun autoRestartUntilMaxAttemptsThenGivesUp() {
        // First four crashes in a burst (counts 1..4) can restart; from the fifth it gives up
        for (count in 1 until RestartPolicy.MAX_ATTEMPTS) {
            val state = RestartPolicy.CrashState(count, t0, t0)
            assertTrue("count=$count should restart", RestartPolicy.shouldAutoRestart(state))
        }
        val last = RestartPolicy.CrashState(RestartPolicy.MAX_ATTEMPTS, t0, t0)
        assertFalse(RestartPolicy.shouldAutoRestart(last))
    }

    @Test
    fun giveUpStateRecoversAfterWindowElapses() {
        // Once given up: another crash in the same burst still gives up; a new burst past the window restores auto-restart
        val exhausted = RestartPolicy.CrashState(
            RestartPolicy.MAX_ATTEMPTS, t0, t0)
        assertFalse(RestartPolicy.shouldAutoRestart(exhausted))

        val stillInside = RestartPolicy.nextState(exhausted, t0 + 5_000)
        assertEquals(RestartPolicy.MAX_ATTEMPTS + 1, stillInside.crashCount)
        assertFalse(RestartPolicy.shouldAutoRestart(stillInside))

        val freshBurst = RestartPolicy.nextState(
            exhausted, t0 + RestartPolicy.CRASH_WINDOW_MS + 1)
        assertEquals(1, freshBurst.crashCount)
        assertTrue(RestartPolicy.shouldAutoRestart(freshBurst))
    }

    private fun delayForBurstCount(count: Int): Long =
        RestartPolicy.restartDelayMs(RestartPolicy.CrashState(count, t0, t0))
}
