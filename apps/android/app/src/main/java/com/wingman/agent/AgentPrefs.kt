package com.wingman.agent

/**
 * Single source of truth for "wingman" SharedPreferences keys (shared by MainActivity /
 * WingmanService / CrashRestartHandler / BootCompletedReceiver) to avoid string key drift.
 */
object AgentPrefs {
    const val NAME = "wingman"

    // A1 config surface (written by MainActivity, read by WingmanService.startCore)
    const val KEY_SERVER_IP = "serverIp"
    const val KEY_SERVER_PORT = "serverPort"
    const val KEY_AGENT_ID = "agentId"
    const val KEY_SERVER_TOKEN = "serverToken"
    const val KEY_CHALLENGE_AUTH = "challengeAuth" // A3-P2 challenge registration auth, default false (P1 plaintext compatibility)

    // A3 reliability surface
    const val KEY_AUTO_START_ON_BOOT = "autoStartOnBoot" // default false (BootStartGate.DEFAULT_ENABLED is the single source)
    const val KEY_CORE_RUNNING = "coreRunning" // whether the service was running at crash time (restart recovery gate)
    const val KEY_CRASH_COUNT = "crashCount" // RestartPolicy.CrashState.crashCount
    const val KEY_CRASH_LAST_AT = "crashLastAt" // CrashState.lastCrashAtMs
    const val KEY_CRASH_WINDOW_START = "crashWindowStart" // CrashState.windowStartMs
    const val KEY_LAST_CRASH_MESSAGE = "lastCrashMessage" // most recent crash summary (for diagnosis)

    // A3 deployment experience surface (restricted-settings guidance, read/written by MainActivity)
    const val KEY_RESTRICTED_HINT_ACK = "restrictedHintAck" // set once the auto-guidance dialog has been shown
}
