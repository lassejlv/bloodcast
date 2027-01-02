//! The loop that turns native input and finished work into state changes and drawing.

use std::collections::HashMap;
use std::io::ErrorKind;
use std::mem;

use serde_json::json;

use crate::app::bindings::apply_hotkey;
use crate::app::commands::{missing_selection, paste};
use crate::app::events::handle;
use crate::app::jobs::{Job, PipeChild, advance, now_ns, request_job, write_atomic};
use crate::app::native::{self, flag, on_windows, path_in};
use crate::app::navigation::{leave, leave_silent, navigate, patience, refresh};
use crate::app::preferences::{prepare_extensions, show_panel, welcome};
use crate::app::state::{Page, State, Window};
use crate::app::toasts::{Tone, present_toast, toast};
use crate::app::view::render;
use crate::extensions::background::{extension_ai, run_schedule};
use crate::extensions::host::{bridge_command, fetch_runtime, pump, start_bridge, with_folders};
use crate::extensions::manage::managed_extensions;
use crate::features::answers::questions::read_moment;
use crate::features::desktop::system::{finish_system, start_system, system_result};
use crate::features::intents::{read_job, unread};
use crate::features::saved::clipboard::clip_received;
use crate::features::saved::history::{load_vault, media_received, save_vault};
use crate::features::saved::shortcuts::sync_snippets;
use crate::search::catalog::Kind;
use crate::search::files::{poll_search, start_search};
use crate::search::index::index_job;

const MILLISECOND: u64 = 1_000_000;
const SECOND: u64 = 1_000 * MILLISECOND;
/// The most text one event carries.
const INPUT: usize = 1_048_576;
/// The largest picture or rich clip taken from the clipboard.
const RICH: usize = 4_194_304;
/// Longer clips stay out of the history.
const LONGEST_CLIP: usize = 32_768;
/// How long the bridge stays after its last work.
const BRIDGE_REST: u64 = 20 * SECOND;
const INDEX_INTERVAL: u64 = 60 * SECOND;

/// One lane of jobs, with the child working on it.
#[derive(Default)]
struct Worker {
    child: Option<PipeChild>,
    job: Job,
    output: Vec<u8>,
}

impl Worker {
    fn advance(&mut self, s: &mut State, lane: u64) {
        self.child = advance(s, self.child.take(), &mut self.job, &mut self.output, lane);
    }

    fn idle(&self) -> bool {
        self.job.kind.is_empty()
    }
}

/// Native input wakes the loop early. A pending debounce needs only one wakeup at its deadline,
/// while a running child still needs regular pipe polling.
pub(crate) fn wait_until(wait_ms: u32, now: u64, due: u64) -> u32 {
    if due == 0 {
        return wait_ms;
    }
    if due <= now {
        return 1;
    }
    let remaining = (due - now).div_ceil(MILLISECOND);
    u32::try_from(remaining).map_or(wait_ms, |remaining| remaining.min(wait_ms))
}

pub(crate) fn should_render(s: &State) -> bool {
    s.changed && s.visible && !s.hide && !s.view.waiting_without_page
}

pub(crate) fn event_loop(s: &mut State) {
    let mut input = vec![0; INPUT];
    let mut clipboard_at = 0;
    if s.settings.history && s.settings.encrypted {
        load_vault(s);
    }
    let mut bridge: Option<PipeChild> = None;
    let mut bridge_output = Vec::new();
    let mut search: Option<PipeChild> = None;
    let mut search_output = Vec::new();
    let mut system: Option<PipeChild> = None;
    let mut system_output = Vec::new();
    let mut system_due = 0;
    let mut fetcher = Worker::default();
    let mut reader = Worker::default();
    let mut helper = Worker::default();
    let mut assistant = Worker::default();
    let mut indexer = Worker::default();
    let mut index_due = now_ns() + INDEX_INTERVAL;
    let mut stirred = 0;
    let mut hidden_at = 0;
    let mut revision = 0;
    let mut idle = 0;
    if s.settings.onboarded && s.catalog.iter().any(|row| row.kind == Kind::Extension) {
        prepare_extensions(s);
    }
    if s.settings.onboarded {
        show_panel(s);
    } else {
        welcome(s);
    }
    while !s.quit {
        let working = s.listing
            || s.store_busy
            || s.market_busy
            || s.asking
            || s.rates_busy
            || s.ocr_busy
            || s.system_busy
            || s.fetching
            || !reader.idle()
            || !s.jobs.is_empty()
            || !s.outbox.is_empty()
            || !s.vault_pending.is_empty()
            || s.file_active
            || s.tasks;
        let busy = working || s.page == Page::Plugin;
        let resting = !s.visible && s.window == Window::Panel && !working;
        let now = now_ns();
        run_schedule(s, now);
        let interval = if busy {
            if now < stirred + 2 * SECOND { 16 } else { 60 }
        } else if s.settings.history {
            500
        } else if resting {
            5000
        } else {
            1000
        };
        let mut wait_ms = wait_until(wait_until(interval, now, s.read_due), now, s.file_due);
        if s.bridge && !s.settings.background.is_empty() {
            wait_ms = wait_until(wait_ms, now, s.schedule_at);
        }
        wait_ms = if indexer.idle() {
            wait_until(wait_ms, now, index_due)
        } else {
            wait_ms.min(32)
        };
        let event = native::poll(wait_ms, &mut input);
        if event != 0 || s.changed {
            stirred = now_ns();
        }
        if s.visible {
            hidden_at = now_ns();
        } else if hidden_at != 0 && now_ns() > hidden_at + patience(s) {
            hidden_at = 0;
            if s.page != Page::Home || !s.query.is_empty() || s.filter != 0 {
                navigate(s, Page::Home);
            }
            tidy(s);
        }
        if event == 40 {
            // Batch notifications from one install, even when the panel is hidden.
            index_due = index_due.min(now_ns() + 750 * MILLISECOND);
        } else {
            handle(s, event, &input);
        }
        if mem::take(&mut s.hide) {
            if s.hotkey || s.tasks {
                native::show(0);
                leave(s);
                s.leaving = !s.hotkey;
            } else {
                s.quit = true;
            }
        }
        if s.leaving && !s.tasks && !s.visible {
            s.quit = true;
        }
        leave_silent(s, now_ns());
        sync_snippets(s);
        if mem::take(&mut s.save) {
            save_settings(s);
        }
        if s.settings.history && s.vault_pending != "vault-load" && now_ns() >= clipboard_at {
            clipboard_at = now_ns() + 450 * MILLISECOND;
            match native::copied() {
                1 => collect_copy(s, &mut input),
                2 => collect_text(s, &mut input),
                _ => {}
            }
        }
        save_vault(s);
        let clock = now_ns();
        if let Some(mut worker) = search.take() {
            if s.page == Page::Files
                && revision == s.file_revision
                && poll_search(s, &mut worker, &mut search_output)
            {
                search = Some(worker);
            } else {
                drop(worker);
                search_output = Vec::new();
                s.file_active = false;
            }
        } else if s.page == Page::Files && s.file_due > 0 && clock >= s.file_due {
            revision = s.file_revision;
            s.file_due = 0;
            search = start_search(s);
            if search.is_some() {
                s.file_active = true;
            } else {
                s.status = "Couldn’t search subfolders".to_owned();
                s.changed = true;
            }
        }
        if s.read_due != 0 && clock >= s.read_due {
            s.read_due = 0;
            if s.visible && unread(s) {
                let job = read_job(s);
                request_job(s, job);
            }
        }
        fetcher.advance(s, 0);
        reader.advance(s, 1);
        helper.advance(s, 2);
        assistant.advance(s, 4);
        if indexer.idle() && clock >= index_due && !s.quit {
            index_due = clock + INDEX_INTERVAL;
            let job = index_job(s);
            request_job(s, job);
        }
        indexer.advance(s, 3);
        for change in mem::take(&mut s.app_key_changes) {
            if !apply_hotkey(&change) {
                toast(
                    s,
                    Tone::Failure,
                    &format!("Shortcut unavailable: {}", change.hotkey),
                );
            }
        }
        if let Some(mut child) = system.take() {
            match child
                .read_available(&mut system_output)
                .map_err(|error| error.kind())
            {
                Ok(1..) | Err(ErrorKind::WouldBlock) if clock < system_due => {
                    system = Some(child);
                }
                Ok(1..) | Err(ErrorKind::WouldBlock) => {
                    drop(child);
                    system_output = Vec::new();
                    finish_system(s, false, "");
                }
                Ok(0) | Err(_) => {
                    system_output = Vec::new();
                    let (ok, message) = system_result(child);
                    finish_system(s, ok, &message);
                }
            }
        } else if !s.system_command.is_empty() {
            let patience = if on_windows() && !s.uninstalling.is_empty() {
                1200
            } else {
                120
            };
            system_due = clock + patience * SECOND;
            system = start_system(s);
            if system.is_none() {
                finish_system(s, false, "");
            }
        }
        if s.visible
            && s.page == Page::Home
            && s.selected == 0
            && s.rows.first().is_some_and(|row| row.icon == "clock")
            && chrono::Utc::now().timestamp() / 60 != s.moment.now / 60
        {
            read_moment(s);
            refresh(s);
            s.changed = true;
        }
        let was_auth = s.auth;
        if busy || matches!(s.page, Page::Store | Page::Product) || !s.outbox.is_empty() {
            idle = clock + BRIDGE_REST;
        }
        if let Some(mut child) = bridge.take() {
            if clock >= idle {
                drop(child);
                bridge_output = Vec::new();
            } else if pump(s, &mut child, &mut bridge_output) {
                bridge = Some(child);
            } else {
                drop(child);
                bridge_output = Vec::new();
                host_error(s);
            }
        } else if !s.outbox.is_empty() {
            let command = bridge_command(s);
            if command.is_empty() {
                if !s.fetching {
                    fetch_runtime(s);
                }
            } else {
                bridge = start_bridge(s, command);
                if bridge.is_none() {
                    host_error(s);
                }
            }
        }
        answer_extensions(s, &mut input);
        if mem::take(&mut s.summoned) && !s.visible && s.window == Window::Panel {
            show_panel(s);
        }
        follow_sign_in(s, was_auth);
        if mem::take(&mut s.binding_cleanup) {
            clean_bindings(s);
        }
        paste_pending(s);
        if should_render(s) {
            s.changed = false;
            render(s);
        }
        if mem::take(&mut s.view.detail_ready) {
            native::detail(s.view.detail.as_bytes());
        }
        present_toast(s);
        if let Some(question) = s.question.take() {
            let cancel = if question.cancel.is_empty() {
                "Cancel"
            } else {
                &question.cancel
            };
            let answer = native::ask(
                question.title.as_bytes(),
                question.message.as_bytes(),
                question.verb.as_bytes(),
                cancel.as_bytes(),
                dialog_icon(&question.icon).as_bytes(),
                flag(question.destructive) | flag(question.remember) << 1,
            );
            s.outbox.push(
                json!({
                    "op": "confirm", "id": question.id,
                    "accepted": answer & 1 != 0, "remember": answer & 2 != 0,
                })
                .to_string(),
            );
        }
    }
}

fn save_settings(s: &mut State) {
    let saved = serde_json::to_vec(&s.settings)
        .map_err(Into::into)
        .and_then(|settings| write_atomic(&path_in(&s.data, "settings.json"), &settings));
    if saved.is_err() {
        toast(s, Tone::Failure, "Couldn’t save settings");
    }
}

/// Hands extensions' menus, settings and requests to the native side, and queues the answers.
fn answer_extensions(s: &mut State, input: &mut [u8]) {
    if !s.bars.is_empty() {
        let host = with_folders(s, bridge_command(s)).join("\n");
        native::bar_host(host.as_bytes(), flag(s.settings.light));
    }
    for bar in mem::take(&mut s.bars) {
        native::bar(bar.id.as_bytes(), bar.view.as_bytes());
    }
    if mem::take(&mut s.managed) {
        native::extensions(json!(managed_extensions(s)).to_string().as_bytes());
    }
    for seq in mem::take(&mut s.questions) {
        let request = extension_ai(s, seq);
        s.outbox.push(request);
    }
    for id in mem::take(&mut s.fronts) {
        let count = native::frontmost(input) as usize;
        let request = front_reply(&id, &String::from_utf8_lossy(&input[..count]));
        s.outbox.push(request);
    }
    for id in mem::take(&mut s.selections) {
        let count = native::selection(input) as usize;
        let text = String::from_utf8_lossy(&input[..count]);
        s.outbox.push(format!(
            r#"{{"op":"selection","id":{},"text":{}}}"#,
            json!(id),
            json!(text)
        ));
        // Extensions only learn that nothing is selected, so say why once.
        if count == 0 && !s.access_offered && !native::access() {
            s.access_offered = true;
            missing_selection(s);
        }
    }
}

/// GTK shows files. The other systems read the whole description.
fn dialog_icon(icon: &str) -> String {
    if !cfg!(target_os = "linux") {
        return icon.to_owned();
    }
    serde_json::from_str::<serde_json::Value>(icon)
        .ok()
        .and_then(|icon| icon["file"].as_str().map(str::to_owned))
        .unwrap_or_default()
}

/// Tells an extension about the app behind the launcher, which comes as a name, a path, a bundle
/// identifier and a window, one per line.
pub(crate) fn front_reply(id: &str, found: &str) -> String {
    let fields: Vec<&str> = found.split('\n').collect();
    let app = match fields[..] {
        [name, path, bundle, window] if !name.is_empty() => json!({
            "name": name, "localizedName": name, "path": path, "bundleId": bundle, "handle": window,
        }),
        _ => serde_json::Value::Null,
    };
    json!({"op": "frontmost", "id": id, "app": app}).to_string()
}

/// Puts the launcher away while an extension signs in, and brings it back afterwards.
fn follow_sign_in(s: &mut State, was_auth: bool) {
    if !was_auth && s.auth && s.visible {
        native::show(0);
        s.visible = false;
    }
    if !s.auth_url.is_empty() {
        native::sign_in(s.auth_url.as_bytes(), s.auth_scheme.as_bytes());
        s.auth_url.clear();
    }
    if was_auth && !s.auth {
        native::sign_in(b"", b"");
        if !s.visible && s.window == Window::Panel {
            show_panel(s);
        }
    }
}

/// Forgets shortcuts of commands that are gone. Those of extensions stay while extensions are off.
fn clean_bindings(s: &mut State) {
    let State {
        settings,
        catalog,
        installed,
        ..
    } = s;
    let extensions = settings.extensions;
    settings.bindings.retain(|entry| {
        let known = catalog
            .iter()
            .chain(&*installed)
            .any(|row| row.id == entry.id);
        if !known && entry.slot != 0 {
            native::bind(entry.slot, 0, 0);
        }
        known || (!extensions && entry.id.contains('/'))
    });
    s.save = true;
}

fn paste_pending(s: &mut State) {
    let can_paste = s.capabilities & 16 != 0;
    let text = mem::take(&mut s.paste_pending);
    if !text.is_empty() {
        let pasted = if can_paste {
            paste(s, 0, text.as_bytes())
        } else {
            0
        };
        if pasted == 1 {
            s.hide = true;
        } else if pasted == 2 {
            // The dialog already said it was copied.
        } else if native::copy(text.as_bytes()) == 1 {
            toast(s, Tone::Info, "Paste unavailable. Copied instead.");
        } else {
            toast(s, Tone::Failure, "Couldn’t paste or copy");
        }
    }
    let secret = mem::take(&mut s.copy_pending);
    if !secret.is_empty() && native::copy_concealed(0, secret.as_bytes()) != 1 {
        toast(s, Tone::Failure, "Couldn’t copy");
    }
    let file = mem::take(&mut s.file_pending);
    if !file.is_empty() {
        let pasted = if s.file_paste && can_paste {
            paste(s, 4, file.as_bytes())
        } else {
            0
        };
        if pasted == 1 {
            s.hide = true;
        } else if pasted == 2 {
            // The dialog already said it was copied.
        } else if !copy_file(s.file_concealed, file.as_bytes()) {
            toast(s, Tone::Failure, "Couldn’t copy the file");
        } else if s.file_paste {
            toast(s, Tone::Info, "Paste unavailable. Copied instead.");
        }
    }
}

fn copy_file(concealed: bool, file: &[u8]) -> bool {
    let copy = if concealed {
        native::copy_concealed
    } else {
        native::copy_rich
    };
    copy(4, file) == 1
}

pub(crate) fn collect_copy(s: &mut State, text: &mut [u8]) {
    let mut media = vec![0; RICH];
    let result = native::rich(&mut media);
    if result == 0 {
        collect_text(s, text);
        return;
    }
    let count = (result >> 8) as usize;
    if (1..=RICH).contains(&count) {
        media_received(s, result & 255, &media[..count]);
    }
}

pub(crate) fn collect_text(s: &mut State, text: &mut [u8]) {
    let count = native::clipboard(text) as usize;
    if count == 0 || count > LONGEST_CLIP {
        return;
    }
    let clip = String::from_utf8_lossy(&text[..count]);
    if !clip.contains('\0') {
        clip_received(s, &clip);
    }
}

pub(crate) fn tidy(s: &mut State) {
    s.notes = Vec::new();
    s.related = Vec::new();
    s.emojis = Vec::new();
    s.terms = Vec::new();
    s.meanings = Vec::new();
    s.places = HashMap::new();
    native::tidy();
}

pub(crate) fn host_error(s: &mut State) {
    s.outbox.clear();
    s.toast_owner = None;
    s.tasks = false;
    s.listing = false;
    s.store_busy = false;
    s.market_busy = false;
    if !s.ask_direct {
        s.asking = false;
    }
    s.rates_busy = false;
    s.ocr_busy = false;
    s.vault_pending.clear();
    s.vault_ready = false;
    if s.page == Page::Plugin || (s.page == Page::Ask && !s.ask_direct) {
        navigate(s, Page::Home);
    }
    let help = if cfg!(target_os = "macos") {
        "Extension support stopped. Try again."
    } else {
        "Install Bun 1.5 or newer and try again."
    };
    toast(s, Tone::Failure, help);
    s.changed = true;
}
