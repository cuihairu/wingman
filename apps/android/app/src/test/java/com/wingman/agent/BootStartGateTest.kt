package com.wingman.agent

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A3 boot auto-start gate (BootStartGate) JVM unit tests.
 */
class BootStartGateTest {

    @Test
    fun enabledWithConfiguredIpPasses() {
        assertTrue(BootStartGate.shouldAutoStart(true, "192.168.1.10"))
    }

    @Test
    fun disabledNeverPasses() {
        assertFalse(BootStartGate.shouldAutoStart(false, "192.168.1.10"))
    }

    @Test
    fun blankIpFailsGate() {
        assertFalse(BootStartGate.shouldAutoStart(true, null))
        assertFalse(BootStartGate.shouldAutoStart(true, ""))
        assertFalse(BootStartGate.shouldAutoStart(true, "   "))
    }

    /**
     * Default-off regression pin (corrected on 2026-09-30 per instruction: the
     * original landing round had recorded an assumption of default-on).
     * Boot auto-start is privileged behavior; the default may only change via an
     * explicit decision -- both the Receiver and MainActivity take their default
     * from this constant, so pinning it pins the product's default behavior.
     */
    @Test
    fun bootAutoStartDefaultsToOff() {
        assertEquals(false, BootStartGate.DEFAULT_ENABLED)
        // When not explicitly enabled (missing prefs key = default), do not pass even if an address is configured
        assertFalse(BootStartGate.shouldAutoStart(BootStartGate.DEFAULT_ENABLED, "192.168.1.10"))
    }
}
