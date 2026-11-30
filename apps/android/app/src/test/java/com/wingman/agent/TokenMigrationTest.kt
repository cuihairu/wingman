package com.wingman.agent

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A3-P2 token migration (SecretStores.migrateToken) JVM unit tests: one-time
 * migration semantics from plaintext to the Keystore-backed store. Both stores
 * use fake implementations (framework-independent, pure logic verification):
 * "clear the plaintext residue once the secure store holds the value" -- does
 * not overwrite a newer secure-side value, does nothing when there is no
 * plaintext, and always clears legacy after migration.
 */
class TokenMigrationTest {

    private class FakeStore : SecretStore {
        var value: String = ""
        var cleared = false
        override fun read(): String = value
        override fun write(value: String) {
            this.value = value
            cleared = false
        }
        override fun clear() {
            value = ""
            cleared = true
        }
    }

    @Test
    fun migratesLegacyTokenToEmptySecureStore() {
        val legacy = FakeStore().apply { value = "wt_legacy" }
        val secure = FakeStore()
        SecretStores.migrateToken(legacy, secure)
        assertEquals("wt_legacy", secure.value)
        assertTrue(legacy.cleared)
        assertEquals("", legacy.value)
    }

    @Test
    fun doesNotOverwriteExistingSecureValue() {
        val legacy = FakeStore().apply { value = "wt_legacy" }
        val secure = FakeStore().apply { value = "wt_new" }
        SecretStores.migrateToken(legacy, secure)
        assertEquals("wt_new", secure.value)
        assertTrue(legacy.cleared)
    }

    @Test
    fun noLegacyTokenIsNoOp() {
        val legacy = FakeStore()
        val secure = FakeStore()
        SecretStores.migrateToken(legacy, secure)
        assertEquals("", secure.value)
        assertFalse(legacy.cleared)
        assertFalse(secure.cleared)
    }

    @Test
    fun emptyLegacyTokenIsNoOp() {
        val legacy = FakeStore().apply { value = "" }
        val secure = FakeStore()
        SecretStores.migrateToken(legacy, secure)
        assertEquals("", secure.value)
        assertFalse(legacy.cleared)
    }

    @Test
    fun migratedValueRoundtripsThroughStore() {
        val legacy = FakeStore().apply { value = "wt_roundtrip" }
        val secure = FakeStore()
        SecretStores.migrateToken(legacy, secure)
        assertEquals("wt_roundtrip", secure.read())
        secure.write("wt_roundtrip")
        assertEquals("wt_roundtrip", secure.read())
    }
}
