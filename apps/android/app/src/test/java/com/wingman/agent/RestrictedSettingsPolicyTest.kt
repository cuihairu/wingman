package com.wingman.agent

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * RestrictedSettingsPolicy pure logic tests (A3 deployment experience): API
 * threshold boundaries and the prompt matrix. See the object's documentation
 * for the decision rationale (cannot distinguish "blocked" from "not enabled").
 */
class RestrictedSettingsPolicyTest {

    @Test
    fun affectedStartsExactlyAtApi33() {
        assertFalse(RestrictedSettingsPolicy.isAffected(31))
        assertFalse(RestrictedSettingsPolicy.isAffected(32))
        assertTrue(RestrictedSettingsPolicy.isAffected(33))
        assertTrue(RestrictedSettingsPolicy.isAffected(34))
    }

    @Test
    fun constantPinsAndroid13() {
        assertEquals(33, RestrictedSettingsPolicy.RESTRICTED_SETTINGS_API)
    }

    @Test
    fun promptsWhenAffectedAccessibilityOffAndNotAcked() {
        assertTrue(RestrictedSettingsPolicy.shouldPrompt(33, false, false))
        assertTrue(RestrictedSettingsPolicy.shouldPrompt(34, false, false))
    }

    @Test
    fun noPromptBelowApi33RegardlessOfOtherInputs() {
        assertFalse(RestrictedSettingsPolicy.shouldPrompt(32, false, false))
        assertFalse(RestrictedSettingsPolicy.shouldPrompt(31, false, false))
    }

    @Test
    fun noPromptWhenAccessibilityAlreadyEnabled() {
        assertFalse(RestrictedSettingsPolicy.shouldPrompt(33, true, false))
        assertFalse(RestrictedSettingsPolicy.shouldPrompt(34, true, false))
    }

    @Test
    fun noPromptAfterAcknowledged() {
        assertFalse(RestrictedSettingsPolicy.shouldPrompt(33, false, true))
        assertFalse(RestrictedSettingsPolicy.shouldPrompt(34, false, true))
    }
}
