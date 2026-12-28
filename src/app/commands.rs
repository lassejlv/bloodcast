use std::path::Path;
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

use crate::app::actions::{actions, can_pin};
use crate::app::bindings::{configure_key, record_launch};
use crate::app::jobs::request_job;
use crate::app::native::{self, path_in, system_path};
use crate::app::navigation::{back, navigate, refresh};
use crate::app::preferences::{show_settings, welcome};
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::extensions::background::{stop_label, turn_off};
use crate::extensions::commands::{start_command, submit_field};
use crate::extensions::discovery::discover;
use crate::extensions::manage::{configure_command, manage_action, manages};
use crate::extensions::store::{open_store, store_action};
use crate::features::ai::assistant::{ai_command, ask_action};
use crate::features::ai::chat::expire_chat;
use crate::features::answers::conversions::rates_job;
use crate::features::answers::questions::read_moment;
use crate::features::desktop::switcher::{ALLOW_TITLES, snapshot_windows, switch_target};
use crate::features::desktop::system::{system_command, uninstall_app};
use crate::features::desktop::windows::move_window;
use crate::features::emoji::picker::{emoji_action, open_emoji};
use crate::features::intents::ask_now;
use crate::features::saved::clipboard::clip_action;
use crate::features::saved::history::toggle_vault;
use crate::features::saved::notes::{note_action, notes_command};
use crate::features::saved::shortcuts::{read_shortcuts, shortcut_action, shortcut_command};
use crate::search::applications::applications;
use crate::search::catalog::{Kind, Row};
use crate::search::files::{FolderVisit, schedule_search};
use crate::search::index::changed_app_keys;

const OPEN_TIMEOUT: Duration = Duration::from_secs(4);

pub(crate) fn open_path(path: &str, app: bool, reveal: bool) -> bool {
    let mut command;
    if cfg!(target_os = "macos") {
        command = Command::new("/usr/bin/open");
        if reveal {
            command.arg("-R");
        }
        command.arg(path);
    } else if cfg!(target_os = "windows") {
        // Explorer splits web addresses at commas.
        if path.contains("://") {
            command = Command::new("rundll32.exe");
            command.args(["url.dll,FileProtocolHandler", path]);
        } else {
            let target = system_path(path);
            command = Command::new("explorer.exe");
            command.arg(if reveal {
                format!("/select,{target}")
            } else {
                target
            });
        }
    } else {
        command = Command::new("gio");
        command.arg(if app && !reveal { "launch" } else { "open" });
        match Path::new(path).parent() {
            Some(folder) if reveal => command.arg(folder),
            _ => command.arg(path),
        };
    }
    opened(&mut command)
}

/// Runs an opener without output and reports whether it succeeded in time.
fn opened(command: &mut Command) -> bool {
    let spawned = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn();
    let Ok(mut child) = spawned else {
        return false;
    };
    let deadline = Instant::now() + OPEN_TIMEOUT;
    loop {
        match child.try_wait() {
            // Explorer exits with 1 even when it opened the path.
            Ok(Some(status)) => {
                return status.success()
                    || (cfg!(target_os = "windows") && status.code() == Some(1));
            }
            Ok(None) if Instant::now() < deadline => thread::sleep(Duration::from_millis(2)),
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                return false;
            }
        }
    }
}

/// Pastes into the app Bloodcast opened over. When macOS doesn't allow that, copies instead, says
/// so and offers the guide, and returns 2.
pub(crate) fn paste(s: &mut State, kind: u32, data: &[u8]) -> u32 {
    let result = native::paste(kind, data);
    if result != 2 {
        return result;
    }
    let copied = if kind == 0 {
        native::copy(data)
    } else {
        native::copy_rich(kind, data)
    };
    if copied != 1 {
        return 0;
    }
    offer_access(
        s,
        "Allow Bloodcast to paste?",
        "Bloodcast needs Accessibility access to paste into other apps. This was copied instead, so you can paste it with ⌘V.",
    );
    2
}

/// Opens the Accessibility guide.
pub(crate) fn allow_access(s: &mut State) {
    #[cfg(target_os = "macos")]
    native::ask_access();
    s.hide = true;
}

/// Says what needs Accessibility access and opens the guide when the user wants to allow it.
pub(crate) fn offer_access(s: &mut State, title: &str, message: &str) {
    if native::confirm(title.as_bytes(), message.as_bytes(), "Allow…".as_bytes(), 0) == 1 {
        allow_access(s);
    }
}

/// Explains why there's no selected text to work with.
pub(crate) fn missing_selection(s: &mut State) {
    if !native::access() {
        offer_access(
            s,
            "Allow Bloodcast to read selected text?",
            "Bloodcast needs Accessibility access to read the text you select in other apps.",
        );
    } else {
        toast(s, Tone::Failure, "Select some text in another app first");
    }
}

/// Runs the action at `index` in the selected row's action list.
pub(crate) fn launch(s: &mut State, index: u64) {
    let Some(row) = s.rows.get(s.selected as usize).cloned() else {
        return;
    };
    let Some(label) = actions(s).into_iter().nth(index as usize) else {
        return;
    };
    let label = label.as_str();
    s.status.clear();
    match s.page {
        Page::Ask => return ask_action(s, &row, label),
        Page::Hotkey | Page::Alias => return configure_key(s),
        Page::Arguments => return submit_field(s),
        _ => {}
    }
    if manages(&row, label) {
        manage_action(s, &row, label);
        return;
    }
    if can_pin(&row)
        && (index != 0 || s.page == Page::Bindings)
        && (label == "Set Alias" || label == "Set Hotkey")
    {
        s.target = row;
        navigate(
            s,
            if label == "Set Alias" {
                Page::Alias
            } else {
                Page::Hotkey
            },
        );
        return;
    }
    match row.kind {
        Kind::Product => return store_action(s, &row, label),
        Kind::Target => {
            if label == ALLOW_TITLES {
                allow_access(s);
            } else {
                switch_target(s, row.target_index, index);
            }
            return;
        }
        Kind::Note => return note_action(s, &row, label),
        Kind::Clip => return clip_action(s, &row, label),
        Kind::Emoji => return emoji_action(s, &row, label),
        Kind::Result => return run_result(s, &row, index),
        _ => {}
    }
    if index != 0 && (label == "Add to Favorites" || label == "Remove from Favorites") {
        if s.settings.favorites.contains(&row.id) {
            s.settings.favorites.retain(|id| *id != row.id);
        } else {
            s.settings.favorites.push(row.id);
        }
        s.save = true;
        refresh(s);
        return;
    }
    if row.kind == Kind::Extension && index != 0 && label == stop_label(&row) {
        turn_off(s, &row.id);
        refresh(s);
        return;
    }
    if matches!(row.kind, Kind::Snippet | Kind::Quicklink | Kind::Prompt) {
        if index == 0 {
            record_launch(s, &row);
        }
        shortcut_action(s, &row, label);
        if label.starts_with("Delete ") {
            s.binding_cleanup = true;
        }
        return;
    }
    if row.kind == Kind::Fallback {
        if row.id == "ask" {
            ask_now(s);
            return;
        }
        if row.id == "files" {
            navigate(s, Page::Files);
            s.dir = s.home.clone();
            s.query = row.preview;
            s.reload_files = true;
            schedule_search(s);
            return;
        }
        if label == "Open in Browser" {
            if open_path(&row.id, false, false) {
                s.hide = true;
            } else {
                toast(s, Tone::Failure, "Couldn’t open the browser");
            }
            return;
        }
    }
    if row.kind == Kind::App && label == "Uninstall Application…" {
        uninstall_app(s, &row);
        return;
    }
    if label == "Put Answer in Search Bar" {
        s.query = row.id;
        read_moment(s);
        refresh(s);
        return;
    }
    if label == "Copy Question and Answer" {
        let text = format!("{} = {}", row.card.left, row.card.right);
        if native::copy(text.as_bytes()) == 1 {
            s.hide = s.hotkey;
        } else {
            toast(s, Tone::Failure, "Couldn’t copy text");
        }
        return;
    }
    if row.kind == Kind::Copy || matches!(label, "Copy Path" | "Copy URL" | "Copy Name") {
        let text = if label == "Copy Name" {
            &row.title
        } else if index != 0 && row.kind == Kind::Copy {
            &s.query
        } else {
            &row.id
        };
        if native::copy(text.as_bytes()) == 1 {
            s.hide = s.hotkey;
            if !s.hotkey {
                s.status = "Copied".to_owned();
            }
        } else {
            toast(s, Tone::Failure, "Couldn’t copy text");
        }
        return;
    }
    if (index != 0 && row.kind != Kind::Extension)
        || matches!(row.kind, Kind::Web | Kind::File | Kind::App)
    {
        if !open_path(&row.id, row.kind == Kind::App, label == "Show in Folder") {
            toast(s, Tone::Failure, &format!("Couldn’t open {}", row.title));
            return;
        }
        s.hide = true;
    }
    record_launch(s, &row);
    if row.window_action != 0 {
        move_window(s, row.window_action);
        return;
    }
    if row.id.starts_with("system:") {
        system_command(s, &row);
        return;
    }
    if row.kind == Kind::Extension {
        run_extension(s, row, label);
        return;
    }
    if row.kind == Kind::Folder {
        s.visits.push(FolderVisit {
            dir: std::mem::replace(&mut s.dir, row.id.clone()),
            query: std::mem::take(&mut s.query),
            filter: s.filter,
            selected: row.id,
        });
        s.filter = 0;
        s.reload_files = true;
        return;
    }
    if row.id == "files" {
        navigate(s, Page::Files);
        s.dir = s.home.clone();
        s.reload_files = true;
        return;
    }
    if row.kind == Kind::Command {
        run_command(s, &row.id);
    }
}

fn run_result(s: &mut State, row: &Row, index: u64) {
    if s.view.pending {
        return;
    }
    if row.id == "form" && s.view.form {
        s.outbox
            .push(format!(r#"{{"op":"submit","action":{index}}}"#));
        return;
    }
    if row.actions.is_empty() {
        back(s);
        return;
    }
    s.outbox.push(format!(
        r#"{{"op":"action","index":{},"action":{index}}}"#,
        s.selected
    ));
}

fn run_extension(s: &mut State, row: Row, label: &str) {
    if !s.bridge || s.listing {
        toast(s, Tone::Failure, "Extension host isn’t ready");
        return;
    }
    if label == "Configure Extension" {
        configure_command(s, &row.id, &row.title);
        return;
    }
    navigate(s, Page::Plugin);
    s.plugin = row.title;
    s.command = row.id;
    if row.fields.is_empty() {
        start_command(s);
    } else {
        s.fields = row.fields;
        s.page = Page::Arguments;
        refresh(s);
    }
}

fn run_command(s: &mut State, id: &str) {
    if id.starts_with("ai:") {
        ai_command(s, id);
        return;
    }
    match id {
        "vault" => toggle_vault(s),
        "rates" => {
            if !s.rates_busy {
                s.rates_busy = true;
                toast(s, Tone::Working, "Fetching ECB reference rates…");
                request_job(s, rates_job());
            }
        }
        "snippets" | "create-snippet" | "quicklinks" | "create-quicklink" | "create-ai-command" => {
            shortcut_command(s, id);
        }
        "ai" => {
            expire_chat(s);
            navigate(s, Page::Ask);
        }
        "windows" => navigate(s, Page::Windows),
        "switch" | "switch-apps" => {
            navigate(s, Page::Switcher);
            if id == "switch-apps" {
                s.filter = 1;
            }
            snapshot_windows(s);
        }
        "bindings" => navigate(s, Page::Bindings),
        "welcome" => welcome(s),
        "store" => open_store(s),
        "create" | "notes" | "toggle-notes" | "daily" => notes_command(s, id),
        "submit" => submit_field(s),
        "settings" => show_settings(s),
        "calculator" => navigate(s, Page::Calculator),
        "emoji" => open_emoji(s),
        "extensions" => {
            navigate(s, Page::Extensions);
            if !s.bridge {
                toast(s, Tone::Failure, "Extension host unavailable");
            }
        }
        "directory" => {
            if open_path(&path_in(&s.data, "extensions"), false, false) {
                s.hide = true;
            } else {
                toast(s, Tone::Failure, "Couldn’t open extensions folder");
            }
        }
        "clipboard" => navigate(s, Page::Clipboard),
        "refresh" => reload(s),
        "history" => {
            s.settings.history = true;
            s.save = true;
            refresh(s);
        }
        "update" => check_updates(s),
        "quit" => s.quit = true,
        _ => {}
    }
}

pub(crate) fn check_updates(s: &mut State) {
    if native::update() == 1 {
        s.hide = true;
    } else {
        toast(s, Tone::Info, "Build from source to update");
    }
}

pub(crate) fn index_updates(s: &mut State) {
    if s.capabilities & 128 == 0 {
        return;
    }
    s.catalog.push(Row {
        id: "update".to_owned(),
        title: "Check for Updates".to_owned(),
        icon: "arrow-down-circle".to_owned(),
        keywords: "upgrade version bloodcast".to_owned(),
        ..Row::default()
    });
}

pub(crate) fn reload(s: &mut State) {
    s.app_revision += 1;
    let catalog = applications(&s.home);
    changed_app_keys(s, &catalog);
    s.catalog = catalog;
    index_updates(s);
    read_shortcuts(s);
    discover(s);
    s.schedule_at = 0;
    refresh(s);
    if !s.bridge {
        toast(s, Tone::Failure, "Extension host unavailable");
    }
}
