package com.wingman.agent

import android.content.Intent
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import org.json.JSONObject

/**
 * Main screen (A1, docs/android-agent-design.md §5.4; A2 capture consent §5.6):
 * server configuration + start/stop + status polling (1s nativeStatus) + permission
 * onboarding (accessibility settings entry, capture consent dialog).
 * A3: boot auto-start switch (the gate consulted by BootCompletedReceiver) + vendor
 * keep-alive guidance (countermeasures for vendor ROM background cleanup, see
 * docs/guides/android-keep-alive.md)
 * + restricted-settings guidance (the top source of out-of-the-box sideload failure on
 * Android 13+; auto-prompts once + a persistent button, see
 * docs/guides/android-restricted-settings.md).
 */
class MainActivity : AppCompatActivity() {

    private lateinit var prefs: android.content.SharedPreferences
    // serverToken goes through the Keystore-backed store (A3-P2; legacy plaintext keys migrated once at wiring time)
    private lateinit var tokenStore: SecretStore
    private lateinit var statusView: TextView
    private val uiHandler = Handler(Looper.getMainLooper())

    // Capture consent (MediaProjection): the result is forwarded to the foreground service;
    // since Android 14 the consent is one-shot per service session, so every new capture
    // session walks the system dialog again (expected behavior)
    private val projectionConsent =
        registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
            if (result.resultCode == RESULT_OK && result.data != null) {
                startService(Intent(this, WingmanService::class.java).apply {
                    action = WingmanService.ACTION_START_CAPTURE
                    putExtra(WingmanService.EXTRA_RESULT_CODE, result.resultCode)
                    putExtra(WingmanService.EXTRA_RESULT_DATA, result.data)
                })
                Toast.makeText(this, R.string.toast_capture_started, Toast.LENGTH_SHORT).show()
            } else {
                Toast.makeText(this, R.string.toast_capture_denied, Toast.LENGTH_SHORT).show()
            }
        }

    private val pollStatus = object : Runnable {
        override fun run() {
            runCatching { WingmanJni.nativeStatus() }.onSuccess { json ->
                statusView.text = formatStatus(json)
            }
            uiHandler.postDelayed(this, 1000)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        prefs = getSharedPreferences("wingman", MODE_PRIVATE)
        tokenStore = SecretStores.tokenStore(this, prefs)

        val ipView = findViewById<EditText>(R.id.editServerIp)
        val portView = findViewById<EditText>(R.id.editServerPort)
        val agentView = findViewById<EditText>(R.id.editAgentId)
        val tokenView = findViewById<EditText>(R.id.editServerToken)

        ipView.setText(prefs.getString("serverIp", "192.168.1.10"))
        portView.setText(prefs.getInt("serverPort", 8888).toString())
        agentView.setText(prefs.getString("agentId", "android-" + android.os.Build.MODEL))
        tokenView.setText(tokenStore.read())

        findViewById<Button>(R.id.btnStart).setOnClickListener {
            saveConfig(ipView, portView, agentView, tokenView)
            startForegroundService(Intent(this, WingmanService::class.java).apply {
                action = WingmanService.ACTION_START
            })
            Toast.makeText(this, R.string.toast_started, Toast.LENGTH_SHORT).show()
        }

        findViewById<Button>(R.id.btnStop).setOnClickListener {
            startService(Intent(this, WingmanService::class.java).apply {
                action = WingmanService.ACTION_STOP
            })
            Toast.makeText(this, R.string.toast_stopped, Toast.LENGTH_SHORT).show()
        }

        findViewById<Button>(R.id.btnCapture).setOnClickListener {
            val manager = getSystemService(android.content.Context.MEDIA_PROJECTION_SERVICE)
                as android.media.projection.MediaProjectionManager
            projectionConsent.launch(manager.createScreenCaptureIntent())
        }

        // Entry point for enabling accessibility (prerequisite for input injection)
        findViewById<Button>(R.id.btnAccessibility).setOnClickListener {
            startActivity(Intent(android.provider.Settings.ACTION_ACCESSIBILITY_SETTINGS))
        }

        // A3 deployment experience: restricted-settings guidance (on Android 13+, sideloading
        // blocks accessibility and other restricted services by default — the root cause of
        // users being unable to flip the toggle in system settings; the three-tier remedies
        // are in the dialog body)
        findViewById<Button>(R.id.btnRestrictedSettingsGuide).setOnClickListener {
            showRestrictedSettingsGuide()
        }

        // A3: boot auto-start switch (off by default, explicitly enabled — BootCompletedReceiver's
        // gating decision reads the same key; default's single source is BootStartGate.DEFAULT_ENABLED)
        val bootView = findViewById<CheckBox>(R.id.checkAutoStartBoot)
        bootView.isChecked = prefs.getBoolean(AgentPrefs.KEY_AUTO_START_ON_BOOT, BootStartGate.DEFAULT_ENABLED)
        bootView.setOnCheckedChangeListener { _, checked ->
            prefs.edit().putBoolean(AgentPrefs.KEY_AUTO_START_ON_BOOT, checked).apply()
        }

        // A3-P2: challenge registration auth switch (off by default = P1 plaintext compatibility —
        // older servers do not understand the challenge field and would reject as missing token)
        val challengeView = findViewById<CheckBox>(R.id.checkChallengeAuth)
        challengeView.isChecked = prefs.getBoolean(AgentPrefs.KEY_CHALLENGE_AUTH, false)
        challengeView.setOnCheckedChangeListener { _, checked ->
            prefs.edit().putBoolean(AgentPrefs.KEY_CHALLENGE_AUTH, checked).apply()
        }

        // A3: vendor keep-alive guidance (vendor ROM countermeasure checklist; full version at docs/guides/android-keep-alive.md)
        findViewById<Button>(R.id.btnKeepAliveGuide).setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle(R.string.keep_alive_guide_title)
                .setMessage(R.string.keep_alive_guide_body)
                .setPositiveButton(android.R.string.ok, null)
                .show()
        }

        statusView = findViewById(R.id.textStatus)
    }

    override fun onResume() {
        super.onResume()
        uiHandler.post(pollStatus)
        maybePromptRestrictedSettings()
    }

    override fun onPause() {
        super.onPause()
        uiHandler.removeCallbacks(pollStatus)
    }

    // A3 deployment experience: on Android 13+ with accessibility disabled, auto-prompt the
    // restricted-settings guidance once when returning to the foreground (decision criteria
    // and the honesty boundary in RestrictedSettingsPolicy). Once shown, the ack is persisted
    // and no auto-prompt occurs; the button entry stays available to revisit at any time.
    private fun maybePromptRestrictedSettings() {
        if (!RestrictedSettingsPolicy.shouldPrompt(
                android.os.Build.VERSION.SDK_INT,
                isAccessibilityEnabled(),
                prefs.getBoolean(AgentPrefs.KEY_RESTRICTED_HINT_ACK, false),
            )
        ) {
            return
        }
        prefs.edit().putBoolean(AgentPrefs.KEY_RESTRICTED_HINT_ACK, true).apply()
        showRestrictedSettingsGuide()
    }

    private fun showRestrictedSettingsGuide() {
        AlertDialog.Builder(this)
            .setTitle(R.string.restricted_settings_guide_title)
            .setMessage(R.string.restricted_settings_guide_body)
            .setPositiveButton(android.R.string.ok, null)
            .show()
    }

    // Same check as WingmanService: the public API has no "blocked by restricted settings"
    // state, so we can only check whether the enabled accessibility services list contains
    // this package. Extracting these three lines into a common layer would need Context
    // injection — not worth it; the two sites are maintained in sync.
    private fun isAccessibilityEnabled(): Boolean {
        val setting = android.provider.Settings.Secure.getString(
            contentResolver, android.provider.Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES)
        return setting?.contains(packageName) == true
    }

    private fun saveConfig(ipView: EditText, portView: EditText, agentView: EditText, tokenView: EditText) {
        prefs.edit()
            .putString("serverIp", ipView.text.toString().trim())
            .putInt("serverPort", portView.text.toString().trim().toIntOrNull() ?: 8888)
            .putString("agentId", agentView.text.toString().trim())
            .apply()
        // The token is never stored in plaintext prefs; it goes through the Keystore-backed store (A3-P2)
        tokenStore.write(tokenView.text.toString().trim())
        // A3-P2: the challenge switch is persisted together with the config (read by WingmanService.startCore)
        prefs.edit()
            .putBoolean(AgentPrefs.KEY_CHALLENGE_AUTH,
                findViewById<CheckBox>(R.id.checkChallengeAuth).isChecked)
            .apply()
    }

    private fun formatStatus(json: String): String {
        val obj = runCatching { JSONObject(json) }.getOrNull() ?: return json
        val script = obj.optJSONObject("script") ?: JSONObject()
        return getString(
            R.string.status_format,
            obj.optString("connectionState", "unknown"),
            if (obj.optBoolean("running")) "yes" else "no",
            script.optString("executionId", "-"),
            if (script.optBoolean("running")) "yes" else "no",
        )
    }
}
