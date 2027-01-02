//! Menu bar and scheduled commands, which run without a page.

use std::fs;

use crate::app::jobs::helper_path;
use crate::app::native::{on_windows, path_in};
use crate::app::navigation::navigate;
use crate::app::state::{Page, State};
use crate::app::toasts::{adopt_toast, orphan_toast, plugin_toast};
use crate::extensions::commands::open_page;
use crate::extensions::protocol::{Reply, encode};
use crate::features::ai::assistant::{default_provider, provider_name};
use crate::features::ai::cli_assistant::{cli_job, cli_path};
use crate::features::ai::cli_models::system_env;
use crate::search::catalog::{Kind, Row};

const SECOND_NS: u64 = 1_000_000_000;

/// What the menu bar shows for one command. An empty view takes its item away.
#[derive(Debug, Clone, Default)]
pub(crate) struct Bar {
    pub(crate) id: String,
    pub(crate) view: String,
}

/// Turns a manifest interval such as "10m" into seconds. Raycast allows no less than 10.
pub(crate) fn interval_seconds(text: &str) -> u64 {
    let Some((at, unit)) = text.char_indices().next_back() else {
        return 0;
    };
    let unit = match unit {
        's' => 1,
        'm' => 60,
        'h' => 3600,
        'd' => 86400,
        _ => return 0,
    };
    match text[..at].parse::<u64>() {
        Ok(count @ 1..=100_000) => (count * unit).max(10),
        _ => 0,
    }
}

pub(crate) fn runs_alone(row: &Row) -> bool {
    row.kind == Kind::Extension && (row.bar || row.every > 0)
}

pub(crate) fn stop_label(row: &Row) -> String {
    if !row.bar {
        "Turn Off Background Refresh"
    } else if on_windows() {
        "Remove from Notification Area"
    } else {
        "Remove from Menu Bar"
    }
    .to_owned()
}

pub(crate) fn background_request(s: &mut State, op: &str, id: &str, extra: &str) {
    s.outbox.push(format!(
        r#"{{"op":"{op}","id":{},"light":{}{extra}}}"#,
        encode(id),
        s.settings.light
    ));
    s.tasks = true;
}

/// Running a menu bar or scheduled command once is what turns it on.
pub(crate) fn turn_on(s: &mut State, id: &str) {
    if s.settings.background.iter().any(|item| item == id)
        || !s.catalog.iter().any(|row| row.id == id && runs_alone(row))
    {
        return;
    }
    s.settings.background.push(id.to_owned());
    s.shown_bars.push(id.to_owned());
    s.save = true;
    s.schedule_at = 0;
}

pub(crate) fn turn_off(s: &mut State, id: &str) {
    s.settings.background.retain(|item| item != id);
    s.shown_bars.retain(|item| item != id);
    s.due.remove(id);
    s.bars.push(Bar {
        id: id.to_owned(),
        view: String::new(),
    });
    background_request(s, "forget", id, "");
    s.save = true;
}

/// Brings back saved menu bar items, starts due commands and says when to look again.
pub(crate) fn run_schedule(s: &mut State, now: u64) {
    if !s.bridge || now < s.schedule_at {
        return;
    }
    s.schedule_at = now + 60 * SECOND_NS;
    let (shown, gone): (Vec<String>, Vec<String>) = std::mem::take(&mut s.shown_bars)
        .into_iter()
        .partition(|id| {
            s.settings.background.contains(id) && s.catalog.iter().any(|row| row.id == *id)
        });
    s.shown_bars = shown;
    s.bars.extend(gone.into_iter().map(|id| Bar {
        id,
        view: String::new(),
    }));
    let scheduled: Vec<(String, bool, u64)> = s
        .catalog
        .iter()
        .filter(|row| runs_alone(row) && s.settings.background.contains(&row.id))
        .map(|row| (row.id.clone(), row.bar, row.every))
        .collect();
    for (id, bar, every) in scheduled {
        if bar && !s.shown_bars.contains(&id) {
            s.shown_bars.push(id.clone());
            background_request(s, "restore", &id, "");
        }
        if every == 0 {
            continue;
        }
        let mut due = s.due.get(&id).copied().unwrap_or(now + 3 * SECOND_NS);
        if now >= due {
            background_request(s, "refresh", &id, "");
            due = now.saturating_add(every.saturating_mul(SECOND_NS));
        }
        s.due.insert(id, due);
        s.schedule_at = s.schedule_at.min(due);
    }
}

/// Tells the bridge how to reach the Ask AI provider for a question an extension asked.
pub(crate) fn extension_ai(s: &State, seq: u64) -> String {
    let provider = default_provider(&s.settings);
    let start = format!(r#"{{"op":"ai","seq":{seq}"#);
    let failed = |error: &str| format!(r#"{start},"error":{}}}"#, encode(error));
    if provider == "apple" {
        let helper = helper_path("Assistant");
        if helper.is_empty() {
            return failed("Choose an AI provider in Settings → Ask AI.");
        }
        return format!(
            r#"{start},"provider":"apple","argv":{},"seconds":60}}"#,
            encode(&[helper.as_str(), "ask"])
        );
    }
    if provider != "codex" && provider != "claude" {
        return format!(r#"{start},"provider":{}}}"#, encode(&provider));
    }
    let Some(path) = cli_path(&s.home, &provider) else {
        return failed(&format!(
            "{} not found. Check your installation.",
            provider_name(&provider)
        ));
    };
    let cwd = path_in(&s.data, "ask");
    if fs::create_dir_all(&cwd).is_err() {
        return failed("Couldn’t prepare the Ask AI folder.");
    }
    // the bridge sends the extension's own prompt, so the job only provides argv and limits
    let job = cli_job(s, &provider, &path, "", &system_env);
    format!(
        r#"{start},"provider":{},"argv":{},"cwd":{},"seconds":{}}}"#,
        encode(&provider),
        encode(&job.argv),
        encode(&cwd),
        job.seconds
    )
}

/// The menu bar reports "refresh<tab>id" when a menu closes and "pick<tab>id<tab>button<tab>key"
/// for a chosen item.
pub(crate) fn bar_event(s: &mut State, text: &str) {
    match *text.split('\t').collect::<Vec<_>>() {
        [_, id] => background_request(s, "refresh", id, r#","user":true"#),
        [_, id, button, key] => {
            let extra = format!(r#","key":{},"right":{}"#, encode(key), button == "right");
            background_request(s, "pick", id, &extra);
        }
        _ => {}
    }
}

/// Handles messages from commands that run without a page. True when there is nothing left to do.
pub(crate) fn background_reply(s: &mut State, response: &Reply) -> bool {
    match response.topic.as_str() {
        "rest" => s.tasks = false,
        "busy" => {
            s.tasks = true;
            adopt_toast(s, &response.id);
        }
        "bar" => {
            turn_on(s, &response.id);
            if s.settings.background.contains(&response.id) {
                s.bars.push(Bar {
                    id: response.id.clone(),
                    view: response.view.clone(),
                });
            }
        }
        "subtitle" => {
            for row in &mut s.catalog {
                if row.id == response.id && row.kind == Kind::Extension {
                    row.subtitle = response.text.clone();
                }
            }
            for row in &mut s.installed {
                if row.id == response.id {
                    row.subtitle = response.text.clone();
                }
            }
            for row in &mut s.rows {
                if row.id == response.id
                    && row.kind == Kind::Extension
                    && row.subtitle != response.text
                {
                    row.subtitle = response.text.clone();
                    s.changed = true;
                }
            }
        }
        "ai" => s.questions.push(response.seq),
        "selection" => s.selections.push(response.id.clone()),
        "frontmost" => s.fronts.push(response.id.clone()),
        "notice" => plugin_toast(s, response),
        "launch" => {
            if s.page != Page::Plugin {
                navigate(s, Page::Home);
            }
            orphan_toast(s);
            s.command = response.id.clone();
            s.plugin = response.title.clone();
            s.depth = 0;
            s.columns = 0;
            s.detail.clear();
            s.fields.clear();
            open_page(s);
            s.summoned = true;
            s.changed = true;
        }
        _ => return false,
    }
    true
}
