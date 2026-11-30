mod commands;
mod hotkeys;
mod ipc;
mod models;
mod state;
mod tray;

use state::AppState;

fn main() {
    tauri::Builder::default()
        .plugin(tauri_plugin_global_shortcut::Builder::new().build())
        .manage(AppState::new("wingman"))
        .setup(|app| {
            if let Err(error) = hotkeys::setup_hotkeys(&app.handle()) {
                eprintln!("failed to set up global hotkeys: {error}");
            }
            if let Err(error) = tray::setup_tray(&app.handle()) {
                eprintln!("failed to set up system tray: {error}");
            }
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            // Connection management
            commands::connection::connect_ipc,
            commands::connection::disconnect_ipc,
            commands::connection::is_connected,
            commands::connection::get_ipc_state,
            // Script management
            commands::scripts::get_scripts,
            commands::scripts::start_script,
            commands::scripts::stop_script,
            commands::scripts::pause_script,
            commands::scripts::resume_script,
            commands::scripts::restart_script,
            commands::scripts::unload_script,
            commands::scripts::start_active_profile_scripts,
            commands::scripts::stop_active_profile_scripts,
            // Script file management (local filesystem, paths constrained inside the scripts root)
            commands::script_files::get_scripts_root,
            commands::script_files::set_scripts_root,
            commands::script_files::list_script_files,
            commands::script_files::read_script_file,
            commands::script_files::write_script_file,
            commands::script_files::delete_script_file,
            // System status
            commands::system::get_system_status,
            commands::system::get_version,
            commands::system::get_runtime_info,
            commands::system::toggle_pause,
            commands::system::pause_all,
            commands::system::resume_all,
            commands::system::stop_all,
            commands::system::is_paused,
            commands::system::reload_hotkeys,
            // Remote registration config (local IPC only)
            commands::config::get_remote_config,
            commands::config::set_remote_config,
            // Screen preview
            commands::screen::capture_screenshot,
            commands::screen::list_monitors,
            // Trigger management
            commands::triggers::get_triggers,
            commands::triggers::add_trigger,
            commands::triggers::remove_trigger,
            commands::triggers::update_trigger,
            commands::triggers::toggle_trigger,
            // Event draining (runtime → GUI log/trigger/screenshot events)
            commands::events::drain_events,
            // Tray control (script notify.tray.* intents reach the frontend via events.drain, then forwarded)
            tray::tray_control,
            // Macro recording (record/stop/playback/save/load)
            commands::macros::macro_record,
            commands::macros::macro_stop,
            commands::macros::macro_play,
            commands::macros::macro_status,
            commands::macros::macro_save,
            commands::macros::macro_load,
            commands::macros::macro_clear,
            // Profile management
            commands::profiles::get_profiles,
            commands::profiles::get_active_profile,
            commands::profiles::set_active_profile,
            commands::profiles::create_profile,
            commands::profiles::delete_profile,
            commands::profiles::update_profile,
            commands::profiles::export_profile_json,
            commands::profiles::import_profile_json,
            // Auto update (update.status / check / download)
            commands::update::get_update_status,
            commands::update::check_update,
            commands::update::download_update,
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
