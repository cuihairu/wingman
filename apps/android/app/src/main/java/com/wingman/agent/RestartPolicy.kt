package com.wingman.agent

/**
 * Backoff and give-up policy for A3 crash auto-restart (docs/android-agent-design.md §7).
 *
 * Pure logic with no Android dependency, directly unit-tested on the JVM (app/src/test).
 *
 * Semantics: consecutive crashes occurring within [CRASH_WINDOW_MS] of the streak's first
 * crash count as the same streak (burst). The restart delay for the Nth crash is
 * BASE_DELAY_MS * 2^(N-1), capped at [MAX_DELAY_MS]; once crashes within a streak reach
 * [MAX_ATTEMPTS], auto-restart is abandoned (guards against crash-storm loops — persistent
 * crashing means the environment is no longer fit for unattended restarts; wait for the
 * user, or for the next boot/manual start to clear the state). A new crash whose gap from
 * the streak start exceeds the window opens a new streak (count resets to 1).
 */
object RestartPolicy {

    /** Max auto-restarts within a streak (gives up starting from the MAX_ATTEMPTS-th crash). */
    const val MAX_ATTEMPTS = 5

    /** Crash streak window: crashes within this interval of the streak start belong to the same streak. */
    const val CRASH_WINDOW_MS = 10 * 60_000L

    /** Base restart delay after the first crash (exponential backoff 1s/2s/4s/...). */
    const val BASE_DELAY_MS = 1_000L

    /** Restart delay cap (actual value under AlarmManager granularity may differ slightly). */
    const val MAX_DELAY_MS = 60_000L

    /** Persisted crash state (read/written by [CrashRestartHandler]). */
    data class CrashState(
        val crashCount: Int,
        val lastCrashAtMs: Long,
        val windowStartMs: Long,
    )

    /** Records a new crash occurring at [nowMs] and returns the advanced state. */
    fun nextState(state: CrashState?, nowMs: Long): CrashState {
        if (state == null) return CrashState(1, nowMs, nowMs)
        val inWindow = nowMs - state.windowStartMs < CRASH_WINDOW_MS
        return if (inWindow) {
            CrashState(state.crashCount + 1, nowMs, state.windowStartMs)
        } else {
            CrashState(1, nowMs, nowMs)
        }
    }

    /** Whether auto-restart should still happen (after giving up, wait for user/boot/manual start to clear). */
    fun shouldAutoRestart(state: CrashState): Boolean = state.crashCount < MAX_ATTEMPTS

    /** Restart delay after this crash. */
    fun restartDelayMs(state: CrashState): Long {
        val exp = (state.crashCount - 1).coerceAtLeast(0)
            .coerceAtMost(20) // defensive clamp: MAX_DELAY caps in far before Long overflow
        return (BASE_DELAY_MS shl exp).coerceAtMost(MAX_DELAY_MS)
    }
}
