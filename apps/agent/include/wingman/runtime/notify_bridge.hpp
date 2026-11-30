#pragma once

namespace wingman::runtime {

/// Subscribe to notify.tray.* intent events on EventHub (emitted by the script
/// layer's notify.trayShow/trayHide/traySetBadge/traySetTooltip via NotifyManager)
/// and forward them to EventBuffer (method = "tray.show"/"tray.hide"/
/// "tray.badge"/"tray.tooltip"). The GUI pulls them via RPC `events.drain` to
/// drive the system tray (tauri TrayIcon).
///
/// The tray itself belongs to the GUI: the runtime only produces intent events;
/// with no GUI attached, events just sit in the bounded buffer with no consumer
/// (see the NotifyManager::tray comment in the lib/wingman notify module).
///
/// Idempotent: repeated calls do not re-subscribe (detected by the fixed
/// subscription name "notify.tray_bridge"). Lives for the whole process with no
/// matching uninstall (EventBuffer/EventHub are both process-level singletons
/// with the same lifetime as the runtime).
void installNotifyBridge();

/// Subscribe to EventHub's unified system event source (systemwatch.* /
/// filewatcher.* / trigger.fired / trigger.action / macro.state /
/// macro.recorded) and forward events as-is to EventBuffer (method matches the
/// event name), for the GUI to pull via `events.drain`. Unlike the tray bridge,
/// names are unchanged (the notify.* bridge strips prefixes).
///
/// Idempotent: repeated calls do not re-subscribe (subscription name
/// "system_event_bridge"). Persistent, with no uninstall.
void installSystemEventBridge();

} // namespace wingman::runtime
