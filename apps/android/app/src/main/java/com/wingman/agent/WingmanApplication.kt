package com.wingman.agent

import android.app.Application

/**
 * A3: process entry point; installs the process-level crash handler (crash
 * self-restart path, docs/android-agent-design.md §7). No other init duties.
 */
class WingmanApplication : Application() {
    override fun onCreate() {
        super.onCreate()
        CrashRestartHandler.install(this)
    }
}
