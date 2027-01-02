use crate::app::actions::{action_title, actions};
use crate::app::commands::{check_updates, launch, open_path, reload};
use crate::app::filters::filters;
use crate::app::jobs::now_ns;
use crate::app::native::{self, draws_pages, flag, path_in};
use crate::app::navigation::{back, dismiss, navigate, refresh, step};
use crate::app::preferences::{
    leave_settings, menu_bar_event, select_provider, show_panel, show_settings, update_preference,
    use_extensions,
};
use crate::app::state::{Page, State, Window};
use crate::app::toasts::{Tone, toast, toast_event};
use crate::app::view::{is_compact, panel_status, selection_only};
use crate::extensions::background::bar_event;
use crate::extensions::manage::manage_event;
use crate::extensions::protocol::select_extension_row;
use crate::extensions::store::{load_artwork, open_store, query_market};
use crate::features::ai::cli_models::{select_effort, select_model};
use crate::features::answers::questions::read_moment;
use crate::features::emoji::picker::emoji_step;
use crate::features::emoji::search::relate_emoji;
use crate::features::emoji::settings::emoji_settings_event;
use crate::features::intents::{ask_now, unread};
use crate::features::saved::notes::{notes_command, save_note};
use crate::features::saved::shortcuts::{expand_snippet, shortcut_command, shortcut_event};
use crate::search::files::schedule_search;
use crate::search::folders::read_folder;

const READ_DELAY_NS: u64 = 350_000_000;

/// Applies one native event. The low byte of `event` is its kind and the rest an index, which
/// for text events is the length of the payload in `text`.
pub(crate) fn handle(s: &mut State, event: u32, text: &[u8]) {
    let kind = event & 255;
    let index = u64::from(event >> 8);
    let payload = payload(text, index);
    if kind == 0 {
        return;
    }
    if kind == 11 {
        s.quit = true;
        return;
    }
    if let (50, Some(content)) = (kind, &payload) {
        bar_event(s, content);
        return;
    }
    if let (53, Some(content)) = (kind, &payload) {
        expand_snippet(s, content);
        return;
    }
    if kind == 55 {
        menu_bar_event(s, index);
        return;
    }
    if kind == 61 {
        toast_event(s, index);
        return;
    }
    if kind == 9 && s.window != Window::Panel {
        // The launcher opens next to Settings on a Mac. An unsaved note or an open dialog comes
        // forward instead.
        if s.window == Window::Preferences && cfg!(target_os = "macos") {
            show_panel(s);
        } else {
            native::front();
        }
        return;
    }
    if s.window == Window::Welcome {
        welcome_event(s, kind, index);
        return;
    }
    if matches!(kind, 16..=21 | 39 | 41..=46 | 51 | 52 | 54 | 56 | 58..=60) {
        settings_event(s, kind, index, text);
        return;
    }
    match s.window {
        Window::Preferences => return,
        Window::Shortcut => return shortcut_event(s, kind, index, text),
        Window::Editor => return editor_event(s, kind, payload),
        Window::Panel | Window::Welcome => {}
    }
    if kind == 34 {
        run_hotkey(s, index);
        return;
    }
    if kind == 9 {
        if s.visible {
            dismiss(s);
        } else {
            show_panel(s);
        }
        return;
    }
    if let (49, Some(url)) = (kind, &payload) {
        if s.page == Page::Plugin {
            let url = serde_json::Value::from(url.as_str());
            s.outbox.push(format!(r#"{{"op":"auth","url":{url}}}"#));
        }
        return;
    }
    if !s.visible {
        return;
    }
    if kind == 10 {
        if s.hotkey && !s.auth {
            dismiss(s);
        }
        return;
    }
    panel_event(s, kind, index, payload);
}

/// The first `length` bytes of `text`, or `None` when it holds fewer.
fn payload(text: &[u8], length: u64) -> Option<String> {
    let bytes = text.get(..usize::try_from(length).ok()?)?;
    Some(String::from_utf8_lossy(bytes).into_owned())
}

fn welcome_event(s: &mut State, kind: u32, index: u64) {
    if kind == 39 {
        use_extensions(s, index == 1);
        return;
    }
    if kind != 24 && kind != 25 {
        return;
    }
    if kind == 24 {
        update_preference(s, 16, index & 1 != 0);
        update_preference(s, 17, index & 2 != 0);
        if index & 4 != 0 && s.settings.extensions {
            open_store(s);
        }
    }
    s.settings.onboarded = true;
    s.save = true;
    show_panel(s);
}

fn editor_event(s: &mut State, kind: u32, payload: Option<String>) {
    match (kind, payload) {
        (22, Some(content)) => {
            if !content.trim_ascii().is_empty() && save_note(s, &content).is_err() {
                native::confirm(
                    "Couldn’t save the note".as_bytes(),
                    "Check disk space and folder permissions. The draft will reopen.".as_bytes(),
                    "Return to Note".as_bytes(),
                    0,
                );
                native::editor(content.as_bytes(), flag(s.editing.is_empty()));
                return;
            }
        }
        (23, _) => {}
        _ => return,
    }
    s.editing.clear();
    s.original.clear();
    show_panel(s);
}

/// Launches the home row bound to a global hotkey slot.
fn run_hotkey(s: &mut State, slot: u64) {
    let bound = s
        .settings
        .bindings
        .iter()
        .find(|b| u64::from(b.slot) == slot);
    let id = match bound {
        Some(b) if !b.id.is_empty() => b.id.clone(),
        _ => return,
    };
    navigate(s, Page::Home);
    let Some(i) = s.rows.iter().position(|row| row.id == id) else {
        return;
    };
    s.selected = i as u64;
    launch(s, 0);
    if s.reload_files {
        read_folder(s);
    }
    if !s.hide && !s.visible && s.window == Window::Panel {
        show_panel(s);
    }
    s.changed = true;
}

/// Re-runs the current page's search after its filter changed.
fn apply_filter(s: &mut State) {
    if s.page == Page::Store {
        query_market(s, false);
    }
    if s.page == Page::Files {
        schedule_search(s);
    } else {
        refresh(s);
    }
}

fn type_query(s: &mut State, query: String) {
    // Typing during a conversation writes the follow-up, only a first question being answered
    // starts over.
    if s.page == Page::Ask && s.chat.is_empty() && s.asking {
        navigate(s, Page::Ask);
    }
    s.query = query;
    s.status.clear();
    if matches!(s.page, Page::Home | Page::Calculator) {
        read_moment(s);
    }
    if s.page == Page::Emoji {
        relate_emoji(s);
    }
    if s.page == Page::Store {
        query_market(s, false);
    }
    if s.page == Page::Files {
        s.restore_file.clear();
        schedule_search(s);
    } else {
        refresh(s);
    }
    s.read_due = if unread(s) {
        now_ns() + READ_DELAY_NS
    } else {
        0
    };
}

/// Runs the selected row's action that a direct shortcut such as pin or delete stands for.
fn run_shortcut_action(s: &mut State, kind: u32) {
    let Some(row) = s.rows.get(s.selected as usize) else {
        return;
    };
    let is_answer = !row.card.left.is_empty();
    let found = actions(s).iter().position(|label| match kind {
        27 => label.starts_with("Pin ") || label.starts_with("Unpin "),
        28 => label.ends_with("Favorites"),
        29 if is_answer => label == "Put Answer in Search Bar",
        29 => label.starts_with("Copy"),
        30 => matches!(
            label.as_str(),
            "Delete Entry" | "Delete Note…" | "Delete Snippet…" | "Delete Quicklink…"
        ),
        _ => false,
    });
    if let Some(i) = found {
        launch(s, i as u64);
    }
}

fn panel_event(s: &mut State, kind: u32, index: u64, payload: Option<String>) {
    if matches!(kind, 1 | 57)
        && let Some(query) = &payload
    {
        type_query(s, query.clone());
    }
    if kind == 7 && s.page == Page::Home && s.filter == 0 && draws_pages() {
        ask_now(s);
        s.changed = true;
        return;
    }
    if is_compact(s) && matches!(kind, 2..=4 | 6 | 27..=30) {
        s.expanded = true;
        s.changed = true;
        return;
    }
    let before = s.selected;
    if kind == 2 || kind == 3 {
        let down = kind == 2;
        if matches!(s.page, Page::Emoji | Page::Plugin) && s.columns > 0 {
            emoji_step(s, down);
        } else {
            for _ in 0..s.columns.max(1) {
                step(s, down);
            }
        }
    }
    if kind == 35 || kind == 36 {
        step(s, kind == 36);
    }
    if kind == 5 {
        back(s);
    }
    if kind == 7 {
        let count = filters(s.page).len() as u64;
        if count > 0 {
            s.filter = (s.filter + 1) % count;
            apply_filter(s);
        }
    }
    if s.page == Page::Plugin {
        if let (47, Some(change)) = (kind, payload) {
            if change.starts_with('{') {
                s.outbox.push(change);
            }
            return;
        }
        if kind == 48 {
            s.outbox.push(r#"{"op":"more"}"#.to_owned());
            return;
        }
        let count = s.view.choices.len() as u64;
        if (kind == 7 && count > 0) || (kind == 32 && index < count) {
            s.view.choice = if kind == 7 {
                (s.view.choice + 1) % count
            } else {
                index
            };
            s.view.pending = true;
            s.changed = true;
            s.outbox
                .push(format!(r#"{{"op":"choose","index":{}}}"#, s.view.choice));
            return;
        }
    }
    if kind == 32 && index < filters(s.page).len() as u64 {
        s.filter = index;
        apply_filter(s);
    }
    if kind == 26 {
        let command = match s.page {
            Page::Home | Page::Notes => return notes_command(s, "create"),
            Page::Snippets => Some("create-snippet"),
            Page::Quicklinks => Some("create-quicklink"),
            _ => None,
        };
        if let Some(id) = command {
            shortcut_command(s, id);
            return;
        }
    }
    if kind == 31 {
        dismiss(s);
        return;
    }
    if kind == 37 && index < 3 && s.page == Page::Store {
        s.market_platform = index;
        refresh(s);
    }
    if matches!(kind, 27..=30) {
        run_shortcut_action(s, kind);
    }
    if kind == 8 {
        show_settings(s);
        return;
    }
    if kind == 38 {
        check_updates(s);
        return;
    }
    if matches!(kind, 12 | 14 | 15) {
        if index >= s.rows.len() as u64 {
            return;
        }
        s.selected = index;
    }
    if matches!(kind, 6 | 15 | 33) {
        open_menu(s, kind == 33);
    }
    if matches!(kind, 4 | 12 | 13) {
        launch(s, if kind == 13 { index } else { 0 });
    }
    if s.page == Page::Store {
        load_artwork(s);
    }
    select_extension_row(s, before);
    if selection_only(s, kind) {
        native::select(
            s.selected as u32,
            panel_status(s, false).as_bytes(),
            action_title(&s.rows[s.selected as usize]).as_bytes(),
        );
        return;
    }
    if s.reload_files {
        read_folder(s);
    }
    s.changed = true;
}

fn open_menu(s: &State, filter: bool) {
    let names = match (filter, s.page) {
        (true, Page::Plugin) => s.view.choices.clone(),
        (true, page) => filters(page),
        (false, _) => actions(s),
    };
    for (i, name) in names.iter().enumerate() {
        native::action(i as u32, name.as_bytes(), flag(filter));
    }
    if !names.is_empty() {
        native::menu(flag(filter));
    }
}

/// Applies a settings event. The settings window can stay open while the launcher is used, so
/// its events count in any window.
pub(crate) fn settings_event(s: &mut State, kind: u32, index: u64, text: &[u8]) {
    match kind {
        16..=18 | 46 | 52 | 54 | 56 => update_preference(s, kind, index == 1),
        19 => {
            if !open_path(&path_in(&s.data, "extensions"), false, false) {
                toast(s, Tone::Failure, "Couldn’t open extensions folder");
            }
        }
        20 => reload(s),
        21 => leave_settings(s, index),
        39 => use_extensions(s, index == 1),
        41 => select_provider(s, index),
        42 | 43 => {
            if let Some(model) = payload(text, index) {
                select_model(s, kind, &model);
            }
        }
        44 | 45 => select_effort(s, kind, index),
        51 => {
            if let Some(change) = payload(text, index) {
                manage_event(s, &change);
            }
        }
        58 => emoji_settings_event(s, kind, 0, payload(text, index).as_deref()),
        59 | 60 => emoji_settings_event(s, kind, index, None),
        _ => {}
    }
}
