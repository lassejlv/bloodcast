use std::path::Path;

use crate::app::actions::can_pin;
use crate::app::bindings::binding;
use crate::app::jobs::now_ns;
use crate::app::native::draws_pages;
use crate::app::state::{Page, State};
use crate::app::toasts::{orphan_toast, settle};
use crate::extensions::commands::choice_rows;
use crate::extensions::manage::manage_rows;
use crate::extensions::protocol::ExtensionView;
use crate::extensions::store::{check_updates, query_market, store_rows};
use crate::features::ai::assistant::{ask_rows, cancel_ask};
use crate::features::answers::questions::answer;
use crate::features::desktop::switcher::switcher_rows;
use crate::features::desktop::windows::window_rows;
use crate::features::emoji::picker::emoji_rows;
use crate::features::intents::home_rows;
use crate::features::saved::clipboard::clipboard_rows;
use crate::features::saved::notes::note_rows;
use crate::features::saved::shortcuts::shortcut_rows;
use crate::search::catalog::{Kind, Row};
use crate::search::files::file_rows;
use crate::search::ranking::rank;

/// How long, in nanoseconds, an extension gets to answer Escape before the launcher leaves it.
const ANSWER_NS: u64 = 1_000_000_000;

/// Rebuilds the rows of the current page and selects the first one.
pub(crate) fn refresh(s: &mut State) {
    s.selected = 0;
    match s.page {
        Page::Snippets | Page::Quicklinks | Page::Substitute => s.rows = shortcut_rows(s),
        Page::Windows => s.rows = rank(&window_rows(), &s.query, &s.settings, false),
        Page::Switcher => s.rows = switcher_rows(s),
        Page::Bindings => {
            let list: Vec<Row> = s
                .catalog
                .iter()
                .filter(|item| can_pin(item))
                .cloned()
                .collect();
            s.rows = rank(&list, &s.query, &s.settings, true);
            s.rows.retain(can_pin);
            for item in &mut s.rows {
                item.actions = vec!["Set Hotkey".to_owned(), "Set Alias".to_owned()];
            }
        }
        Page::Alias | Page::Hotkey => {
            let entry = binding(&s.settings, &s.target.id);
            let current = if s.page == Page::Alias {
                entry.alias
            } else {
                entry.hotkey
            };
            let hint = if current.is_empty() {
                "Not set".to_owned()
            } else {
                format!("{current} · Submit blank to remove")
            };
            s.rows = vec![Row {
                id: "binding".to_owned(),
                title: s.target.title.clone(),
                subtitle: hint,
                icon: "keyboard".to_owned(),
                ..Row::default()
            }];
        }
        Page::Ask => ask_rows(s),
        Page::Home => {
            s.rows = home_rows(s);
            for row in &mut s.rows {
                if row.id == "vault" && row.kind == Kind::Command {
                    let state = if s.settings.encrypted { "On" } else { "Off" };
                    row.subtitle = state.to_owned();
                }
            }
            match s.filter {
                1 => s.rows.retain(|r| r.kind == Kind::App),
                2 => s.rows.retain(|r| can_pin(r) && r.kind != Kind::App),
                _ => {}
            }
        }
        Page::Extensions => s.rows = manage_rows(s),
        Page::Calculator => {
            s.rows = answer(&s.query, &s.moment, &s.rates).into_iter().collect();
        }
        Page::Clipboard => {
            s.rows = clipboard_rows(s);
            if s.settings.history {
                let label = if s.settings.encrypted {
                    "Remove Encrypted History…"
                } else {
                    "Enable Encrypted History…"
                };
                for entry in &mut s.rows {
                    entry.actions.push(label.to_owned());
                }
            }
        }
        Page::Notes => s.rows = note_rows(s),
        Page::Emoji => {
            if draws_pages() {
                s.columns = 8;
            }
            s.rows = emoji_rows(s);
        }
        Page::Store | Page::Product => s.rows = store_rows(s),
        Page::Files => s.rows = file_rows(s),
        Page::Arguments => {
            let field = &s.fields[s.field as usize];
            if field.kind == "dropdown" {
                s.rows = choice_rows(field, &s.query);
                return;
            }
            let hint = if field.required {
                "Required"
            } else {
                "Optional"
            };
            s.rows = vec![Row {
                id: "submit".to_owned(),
                title: field.placeholder.clone(),
                subtitle: hint.to_owned(),
                icon: "command".to_owned(),
                ..Row::default()
            }];
        }
        Page::Plugin => {
            if s.plugin.is_empty() {
                s.rows.clear();
                return;
            }
            if s.rows.is_empty() {
                s.plugin_loading = true;
            }
            s.view.pending = true;
            let text = serde_json::Value::from(s.query.as_str());
            s.outbox.push(format!(r#"{{"op":"search","text":{text}}}"#));
        }
    }
}

/// Opens `page` from a clean slate, ending whatever the previous page had running.
pub(crate) fn navigate(s: &mut State, page: Page) {
    if page != Page::Notes {
        s.notes = Vec::new();
    }
    s.read_due = 0;
    s.leave_due = 0;
    if matches!(s.page, Page::Store | Page::Product) && !matches!(page, Page::Store | Page::Product)
    {
        s.market_seq += 1;
        if s.bridge {
            s.outbox.push(r#"{"op":"market-stop"}"#.to_owned());
        }
        s.market = Vec::new();
        s.market_busy = false;
        s.market_error.clear();
        s.market_more = false;
    }
    if s.page == Page::Files {
        s.file_revision += 1;
        s.file_due = 0;
        s.files = Vec::new();
        s.found = Vec::new();
        s.visits.clear();
        s.restore_file.clear();
    }
    if s.page == Page::Switcher {
        s.targets.clear();
    }
    s.auth = false;
    if s.asking && !s.ask_direct {
        s.outbox.push(r#"{"op":"cancel-ask"}"#.to_owned());
    }
    s.answer.clear();
    s.asking = false;
    s.ask_direct = false;
    s.asked.clear();
    s.asked_title.clear();
    if s.page == Page::Plugin {
        if !s.plugin.is_empty() {
            s.outbox.push(r#"{"op":"close"}"#.to_owned());
            orphan_toast(s);
        }
        settle(s);
    }
    s.expanded = false;
    s.extension.clear();
    s.page = page;
    s.plugin_loading = false;
    s.depth = 0;
    s.columns = 0;
    s.query.clear();
    s.filter = 0;
    s.detail.clear();
    s.placeholder.clear();
    s.plugin.clear();
    s.view = ExtensionView::default();
    s.question = None;
    s.args.clear();
    s.field = 0;
    s.fields.clear();
    s.status.clear();
    if matches!(page, Page::Store | Page::Extensions) {
        check_updates(s);
    }
    refresh(s);
}

pub(crate) fn dismiss(s: &mut State) {
    s.hide = true;
    s.dismissed = true;
}

/// Settles the page after the launcher closed. Window targets are only valid while it is open,
/// so that page never comes back.
pub(crate) fn leave(s: &mut State) {
    s.visible = false;
    if !s.dismissed || s.page == Page::Switcher {
        navigate(s, Page::Home);
    }
    s.dismissed = false;
}

/// How long, in nanoseconds, a closed launcher keeps its place. An untouched home screen only
/// waits to free memory.
pub(crate) fn patience(s: &State) -> u64 {
    if s.page == Page::Home && s.query.is_empty() && s.filter == 0 {
        20_000_000_000
    } else {
        90_000_000_000
    }
}

pub(crate) fn step(s: &mut State, down: bool) {
    let n = s.rows.len() as u64;
    if n == 0 {
        return;
    }
    s.selected = match s.selected {
        current if down => (current + 1) % n,
        0 => n - 1,
        current => current - 1,
    };
}

/// Backs out one level: the query first, then the page, then the launcher.
pub(crate) fn back(s: &mut State) {
    if s.page == Page::Ask && (s.asking || !s.chat.is_empty()) {
        if s.chat.is_empty() {
            // A first question still being answered starts over, a conversation stays for later.
            navigate(s, Page::Ask);
            return;
        }
        // A typed follow-up goes first, then a pending answer, then the conversation.
        if !s.query.is_empty() {
            s.query.clear();
            refresh(s);
            return;
        }
        if s.asking {
            cancel_ask(s);
            return;
        }
    }
    if s.page == Page::Plugin && !s.view.drawn {
        // There's no page to go back from yet, and nobody to ask.
        navigate(s, Page::Home);
        return;
    }
    if !s.query.is_empty() && !(s.page == Page::Plugin && s.depth > 0) {
        s.query.clear();
        if s.page == Page::Store {
            query_market(s, false);
        }
        if s.page == Page::Files {
            s.file_due = 0;
            s.file_revision += 1;
            s.found = Vec::new();
            s.status.clear();
            s.restore_file.clear();
        }
        refresh(s);
        return;
    }
    if s.page == Page::Files && s.dir != s.home {
        if let Some(visit) = s.visits.pop() {
            s.dir = visit.dir;
            s.query = visit.query;
            s.filter = visit.filter;
            s.restore_file = visit.selected;
        } else {
            s.dir = Path::new(&s.dir)
                .parent()
                .map_or_else(|| s.home.clone(), |dir| dir.to_string_lossy().into_owned());
        }
        s.reload_files = true;
    } else if s.page == Page::Plugin {
        s.outbox.push(r#"{"op":"back"}"#.to_owned());
        if s.leave_due == 0 {
            s.leave_due = now_ns() + ANSWER_NS;
        }
    } else if s.page == Page::Product {
        s.page = Page::Store;
        s.query = s.store_query.clone();
        s.filter = s.store_filter;
        s.status.clear();
        refresh(s);
        select_last(s, &s.product.clone());
    } else if s.page == Page::Extensions && !s.extension.is_empty() {
        let id = format!("extension:{}", s.extension);
        s.extension.clear();
        refresh(s);
        select_last(s, &id);
    } else if s.page != Page::Home || s.filter != 0 {
        navigate(s, Page::Home);
    } else {
        s.hide = true;
    }
}

/// Leaves a command that didn't answer Escape in time. Going home also ends it.
pub(crate) fn leave_silent(s: &mut State, now: u64) {
    if s.leave_due != 0 && now >= s.leave_due {
        navigate(s, Page::Home);
        s.changed = true;
    }
}

fn select_last(s: &mut State, id: &str) {
    if let Some(i) = s.rows.iter().rposition(|row| row.id == id) {
        s.selected = i as u64;
    }
}
