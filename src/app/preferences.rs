use std::fs;

use crate::app::commands::reload;
use crate::app::native::{self, flag, path_in};
use crate::app::navigation::navigate;
use crate::app::state::{Page, State, Window};
use crate::app::toasts::{Tone, toast};
use crate::app::view::render;
use crate::extensions::host::{bridge_command, fetch_runtime};
use crate::extensions::store::open_store;
use crate::features::ai::assistant::{default_provider, providers};
use crate::features::ai::cli_assistant::cli_path;
use crate::features::ai::cli_models::{codex_models, effort_index, model_menu};
use crate::features::emoji::picker::open_emoji;
use crate::features::emoji::settings::send_emoji_settings;
use crate::features::saved::history::{clear_vault, toggle_vault};

/// Packs the AI settings for the native window. Bits 9–11 hold the provider menu index, bits
/// 12–13 report CLI discovery and bits 14–16 and 17–19 hold the Codex and Claude Code effort
/// menu indices. Bit 20 is compact mode and bit 21 is expanding snippets in other apps.
/// Bit 23 asks for `⌘ Space` instead of Spotlight, and the capabilities' bit 22 says it's ours.
pub(crate) fn ai_settings_flags(s: &State) -> u32 {
    let preferred = default_provider(&s.settings);
    let provider = providers()
        .iter()
        .position(|id| *id == preferred)
        .unwrap_or(0);
    let mut flags = (provider as u32) << 9;
    if cli_path(&s.home, "codex").is_some() {
        flags |= 1 << 12;
    }
    if cli_path(&s.home, "claude").is_some() {
        flags |= 1 << 13;
    }
    flags
        | (effort_index(&s.settings.codex_effort) << 14)
        | (effort_index(&s.settings.claude_effort) << 17)
        | (flag(s.settings.compact) << 20)
        | (flag(s.settings.expand_snippets) << 21)
        | (flag(s.settings.replace_spotlight) << 23)
        | (flag(s.settings.menu_bar) << 24)
}

/// show or hide the menu bar item the settings ask for
///
/// @param s app state
pub(crate) fn place_menu_bar(s: &State) {
    #[cfg(target_os = "macos")]
    native::menu_bar(flag(s.settings.menu_bar));
    #[cfg(not(target_os = "macos"))]
    let _ = s;
}

/// handle a pick from the menu bar item, which works whatever window is open
///
/// @param s app state
/// @param index 0 opens the launcher, 1 opens settings
pub(crate) fn menu_bar_event(s: &mut State, index: u64) {
    match (index, s.window) {
        (1, Window::Panel | Window::Preferences) => show_settings(s),
        (0, Window::Panel) if !s.visible => show_panel(s),
        (0, Window::Panel) => {}
        (0, Window::Preferences) => show_panel(s),
        // an unsaved note or an open dialog comes forward instead
        _ => native::front(),
    }
}

/// register the launcher shortcut the settings ask for
///
/// @param s app state, whose capabilities learn the shortcut it got
pub(crate) fn register_launch_key(s: &mut State) {
    #[cfg(target_os = "macos")]
    {
        // ⌥ Space, ⌃ ⌥ Space and ⌘ Space
        const LAUNCH_KEYS: u32 = 2 | 8 | 1 << 22;
        let keys = native::launch_key(flag(s.settings.replace_spotlight));
        s.capabilities = (s.capabilities & !LAUNCH_KEYS) | keys;
    }
    s.hotkey = s.capabilities & 2 != 0;
}

pub(crate) fn select_provider(s: &mut State, index: u64) {
    // The first provider only runs on macOS.
    if index == 0 && !cfg!(target_os = "macos") {
        return;
    }
    let Some(id) = providers().into_iter().nth(index as usize) else {
        return;
    };
    s.settings.ask_provider = id;
    s.save = true;
}

pub(crate) fn show_settings(s: &mut State) {
    s.window = Window::Preferences;
    s.visible = false;
    native::show(0);
    navigate(s, Page::Home);
    let flags = s.capabilities
        | ai_settings_flags(s)
        | (flag(s.settings.encrypted) << 5)
        | (flag(s.settings.extensions) << 8);
    let codex = model_menu(&s.settings.codex_model, &codex_models(&s.home));
    let claude = model_menu(
        &s.settings.claude_model,
        &["sonnet", "opus", "haiku", "fable"].map(String::from),
    );
    // the window reads these while it builds
    send_emoji_settings(s, "", false);
    native::settings(
        flag(s.settings.light),
        flag(s.settings.glass),
        flag(s.settings.history),
        flags,
        codex.as_bytes(),
        claude.as_bytes(),
    );
}

/// Handles the settings window closing, which happens before it hands an action back to the
/// launcher.
pub(crate) fn leave_settings(s: &mut State, destination: u64) {
    // Closed while the launcher or an editor is in use.
    if s.window != Window::Preferences && (destination == 0 || s.window != Window::Panel) {
        return;
    }
    match destination {
        1 => navigate(s, Page::Bindings),
        2 => navigate(s, Page::Clipboard),
        3 => toggle_vault(s),
        4 if s.settings.extensions => open_store(s),
        5 if s.settings.extensions => navigate(s, Page::Extensions),
        6 => {
            welcome(s);
            return;
        }
        7 => navigate(s, Page::Ask),
        8 => open_emoji(s),
        _ => {}
    }
    show_panel(s);
}

pub(crate) fn welcome(s: &mut State) {
    s.window = Window::Welcome;
    s.visible = false;
    native::show(0);
    navigate(s, Page::Home);
    native::welcome(
        s.capabilities | (flag(s.settings.extensions) << 8),
        flag(s.settings.light),
        flag(s.settings.history),
        path_in(&s.assets, "icons/cuebar.png").as_bytes(),
    );
}

pub(crate) fn show_panel(s: &mut State) {
    s.window = Window::Panel;
    s.visible = true;
    s.changed = false;
    render(s);
    native::show(1);
}

pub(crate) fn use_extensions(s: &mut State, on: bool) {
    if s.settings.extensions != on {
        s.settings.extensions = on;
        s.save = true;
        reload(s);
    }
    if on {
        prepare_extensions(s);
        return;
    }
    s.fetching = false;
    s.jobs.retain(|job| job.kind != "runtime");
    let runtime = path_in(&s.data, "runtime");
    if s.settings.encrypted || fs::symlink_metadata(&runtime).is_err() {
        return;
    }
    if fs::remove_dir_all(&runtime).is_err() {
        toast(s, Tone::Failure, "Couldn’t remove the extension files");
    }
}

pub(crate) fn prepare_extensions(s: &mut State) {
    if s.settings.extensions && !s.fetching && bridge_command(s).is_empty() {
        fetch_runtime(s);
    }
}

/// Applies a switch from the settings or welcome window, named by its event code.
pub(crate) fn update_preference(s: &mut State, code: u32, value: bool) {
    match code {
        16 => s.settings.light = value,
        17 => {
            s.settings.history = value;
            if !value {
                if s.settings.encrypted || s.vault_ready || !s.vault_pending.is_empty() {
                    clear_vault(s);
                }
                s.clips.clear();
                s.pinned_clips.clear();
                s.media.clear();
                s.last_clip.clear();
            }
        }
        18 => s.settings.glass = value,
        46 => s.settings.compact = value,
        52 => {
            s.settings.expand_snippets = value;
            s.snippets_changed = true;
        }
        54 => {
            s.settings.replace_spotlight = value;
            register_launch_key(s);
        }
        56 => {
            s.settings.menu_bar = value;
            place_menu_bar(s);
        }
        _ => {}
    }
    s.save = true;
}
