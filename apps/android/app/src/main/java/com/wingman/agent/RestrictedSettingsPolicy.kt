package com.wingman.agent

/**
 * Restricted-settings onboarding decision (A3 deployment experience,
 * docs/mobile-support-feasibility.md §5.2).
 *
 * Honest boundary: the public API cannot distinguish "accessibility is blocked by
 * restricted settings" from "the user has not enabled accessibility yet" — the
 * system does not expose that state. So the rule is: prompt only when
 * API >= 33 (the threshold where restricted settings take effect) AND accessibility
 * is not enabled AND onboarding has not been acknowledged; after one acknowledgment
 * no auto prompt is shown again (the button entry point stays).
 * "Accessibility failure detection and reporting" relies on a reserved slot in
 * device.capabilities; tracked separately, not implemented.
 */
object RestrictedSettingsPolicy {
    /** From Android 13 (API 33) on, restricted settings apply to sideloaded apps. */
    const val RESTRICTED_SETTINGS_API = 33

    fun isAffected(apiLevel: Int): Boolean = apiLevel >= RESTRICTED_SETTINGS_API

    fun shouldPrompt(
        apiLevel: Int,
        accessibilityEnabled: Boolean,
        promptAcknowledged: Boolean,
    ): Boolean = isAffected(apiLevel) && !accessibilityEnabled && !promptAcknowledged
}
