package com.wingman.agent

/**
 * Gating decision for A3 boot auto-start (docs/android-agent-design.md §7).
 *
 * Pure logic with no Android dependency, directly unit-tested on the JVM (app/src/test).
 * The receiver stays a thin shell, only assembling parameters and calling this decision.
 *
 * Semantics: allow start only when the user switch is on (**off by default, explicitly
 * enabled** — corrected 2026-09-30; the original "on by default" was an assumption recorded
 * during the landing round; boot auto-start is a privileged behavior and requires explicit
 * user opt-in) and the server address is non-blank — spinning up on a never-configured device
 * with the default IP is pointless.
 *
 * [DEFAULT_ENABLED] is the single source of truth for this default: both the receiver and
 * MainActivity must read prefs through it; do not write literal true/false again.
 */
object BootStartGate {

    /** Boot auto-start default: off (explicit opt-in). Changing it changes the product default behavior and requires review. */
    const val DEFAULT_ENABLED = false

    fun shouldAutoStart(autoStartEnabled: Boolean, serverIp: String?): Boolean =
        autoStartEnabled && !serverIp.isNullOrBlank()
}
