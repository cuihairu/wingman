use tauri::{
    menu::{Menu, MenuItem},
    tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent},
    AppHandle, Manager, Runtime,
};

/// Runtime tray intents → system tray control (arrive via script notify.trayShow/…
/// through events.drain; see the frontend events.ts tray.* dispatch).
///
/// action: "show" / "hide" / "badge" / "tooltip"; a null text for badge/tooltip
/// clears the corresponding state. show/hide are idempotent. tauri v2 TrayIcon
/// has no badge label API (confirmed by the three-leg E0599 in nightly
/// 37240534697), so "badge" explicitly returns an error for the frontend to log
/// instead of inventing no-op semantics; errors are uniformly returned to the frontend for logging.
#[tauri::command]
pub fn tray_control(app: AppHandle, action: String, text: Option<String>) -> Result<(), String> {
    let tray = app
        .tray_by_id("main-tray")
        .ok_or_else(|| "tray not initialized".to_string())?;
    let result = match action.as_str() {
        "show" => tray.set_visible(true),
        "hide" => tray.set_visible(false),
        "badge" => {
            let _ = text;
            return Err(
                "tray badge not supported: tauri v2 TrayIcon has no badge label API".to_string(),
            )
        }
        "tooltip" => tray.set_tooltip(text.as_deref()),
        other => return Err(format!("unknown tray action: {other}")),
    };
    result.map_err(|e| e.to_string())
}

/// Set up the system tray: left-click toggles window visibility, and the
/// right-click menu offers show/hide and quit.
///
/// Called only once during setup. Window close behavior (minimize to tray vs
/// quit) is controlled by the frontend window-close event; this function only
/// handles tray interactions.
pub fn setup_tray<R: Runtime>(app: &AppHandle<R>) -> tauri::Result<()> {
    let show_item = MenuItem::with_id(app, "tray_show", "显示/隐藏", true, None::<&str>)?; // i18n-keep
    let quit_item = MenuItem::with_id(app, "tray_quit", "退出 Wingman", true, None::<&str>)?; // i18n-keep
    let menu = Menu::with_items(app, &[&show_item, &quit_item])?;

    TrayIconBuilder::with_id("main-tray")
        .tooltip("Wingman")
        .icon(app.default_window_icon().cloned().unwrap())
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| match event.id.as_ref() {
            "tray_show" => {
                toggle_main_window(app);
            }
            "tray_quit" => {
                app.exit(0);
            }
            _ => {}
        })
        .on_tray_icon_event(|tray, event| {
            if let TrayIconEvent::Click {
                button: MouseButton::Left,
                button_state: MouseButtonState::Up,
                ..
            } = event
            {
                toggle_main_window(tray.app_handle());
            }
        })
        .build(app)?;

    Ok(())
}

fn toggle_main_window<R: Runtime>(app: &AppHandle<R>) {
    if let Some(window) = app.get_webview_window("main") {
        if window.is_visible().unwrap_or(false) {
            let _ = window.hide();
        } else {
            let _ = window.show();
            let _ = window.set_focus();
        }
    }
}
