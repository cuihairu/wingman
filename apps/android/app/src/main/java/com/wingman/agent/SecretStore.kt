package com.wingman.agent

import android.content.Context
import android.content.SharedPreferences
import androidx.security.crypto.EncryptedSharedPreferences
import androidx.security.crypto.MasterKeys

/**
 * serverToken storage abstraction (A3-P2 security evolution: token moved to the
 * Android Keystore, docs/agent-token-auth-design.md §4.3).
 *
 * - [EncryptedSecretStore]: Keystore master key + EncryptedSharedPreferences;
 *   plaintext no longer lands in regular prefs (the M1 shape had a low trust level).
 * - [PlainSecretStore]: the legacy plaintext key in the "wingman" prefs, kept only
 *   as the migration source.
 * - [migrateToken]: pure function (covered by JVM unit tests); semantics are
 *   "once secure holds a value, clear the plaintext residue" — when legacy is
 *   non-empty, migrate first (write only if secure is empty, never overwriting a
 *   newer value the user set on the secure side), then unconditionally clear legacy.
 */
interface SecretStore {
    fun read(): String
    fun write(value: String)
    fun clear()
}

/** Legacy plaintext store (migration source; JVM tests use a fake implementation instead). */
class PlainSecretStore(private val prefs: SharedPreferences) : SecretStore {
    override fun read(): String = prefs.getString(AgentPrefs.KEY_SERVER_TOKEN, "") ?: ""
    override fun write(value: String) {
        prefs.edit().putString(AgentPrefs.KEY_SERVER_TOKEN, value).apply()
    }
    override fun clear() {
        prefs.edit().remove(AgentPrefs.KEY_SERVER_TOKEN).apply()
    }
}

/** Keystore-encrypted store (on-device verification item: the master key is created on first launch and destroyed on uninstall). */
class EncryptedSecretStore(context: Context) : SecretStore {
    private val prefs: SharedPreferences = run {
        val masterKey = MasterKeys.getOrCreate(MasterKeys.AES256_GCM_SPEC)
        EncryptedSharedPreferences.create(
            "wingman_secure",
            masterKey,
            context,
            EncryptedSharedPreferences.PrefKeyEncryptionScheme.AES256_SIV,
            EncryptedSharedPreferences.PrefValueEncryptionScheme.AES256_GCM,
        )
    }

    override fun read(): String = prefs.getString(AgentPrefs.KEY_SERVER_TOKEN, "") ?: ""
    override fun write(value: String) {
        prefs.edit().putString(AgentPrefs.KEY_SERVER_TOKEN, value).apply()
    }
    override fun clear() {
        prefs.edit().remove(AgentPrefs.KEY_SERVER_TOKEN).apply()
    }
}

object SecretStores {
    /**
     * Assembles the token store: the Keystore-encrypted store + a one-time migration
     * of the legacy plaintext key.
     * Idempotent (migration is pure cleanup when secure already holds a value); if
     * EncryptedSharedPreferences fails to initialize, fall back to the plain store
     * (keeps availability, visible in logs), same behavior as P1.
     */
    fun tokenStore(context: Context, prefs: SharedPreferences): SecretStore {
        val secure = try {
            EncryptedSecretStore(context)
        } catch (e: Exception) {
            android.util.Log.e("SecretStore", "EncryptedSharedPreferences unavailable, fallback to plain prefs", e)
            return PlainSecretStore(prefs)
        }
        val legacy = PlainSecretStore(prefs)
        migrateToken(legacy, secure)
        return secure
    }

    /** Migration semantics are documented in the file header; no framework dependency on either store implementation, JVM-unit-testable. */
    fun migrateToken(legacy: SecretStore, secure: SecretStore) {
        val value = legacy.read()
        if (value.isEmpty()) return
        if (secure.read().isEmpty()) {
            secure.write(value)
        }
        legacy.clear()
    }
}
