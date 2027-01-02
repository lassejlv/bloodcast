//! Messages from the extension bridge, one JSON object per line.

use std::borrow::Cow;

use serde::{Deserialize, Serialize};

use crate::app::navigation::{dismiss, navigate, refresh};
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, orphan_toast, plugin_toast, toast};
use crate::extensions::background::background_reply;
use crate::extensions::manage::adopt;
use crate::extensions::store::{
    market_response, refresh_in_place, refresh_store, updates_response,
};
use crate::features::ai::assistant::finish_ask;
use crate::features::saved::history::{finish_ocr, vault_response};
use crate::search::catalog::{Argument, Kind, Row};

#[derive(Debug, Clone, Default, Deserialize)]
#[serde(default)]
pub(crate) struct Item {
    pub(crate) id: String,
    pub(crate) title: String,
    pub(crate) subtitle: String,
    pub(crate) icon: String,
    pub(crate) actions: Vec<String>,
    pub(crate) fields: Vec<Argument>,
    pub(crate) author: String,
    pub(crate) source: String,
    pub(crate) installed: bool,
    pub(crate) managed: bool,
    pub(crate) changed: bool,
    pub(crate) remote: bool,
    pub(crate) available: bool,
    pub(crate) avatar: String,
    pub(crate) downloads: String,
    pub(crate) categories: Vec<String>,
    pub(crate) platforms: Vec<String>,
    #[serde(rename = "storeUrl")]
    pub(crate) store_url: String,
    pub(crate) commands: Vec<String>,
    pub(crate) mode: String,
    pub(crate) interval: u64,
    pub(crate) note: String,
}

#[derive(Debug, Clone, Default, Deserialize)]
#[serde(default)]
pub(crate) struct Reply {
    pub(crate) payload: String,
    pub(crate) text: String,
    pub(crate) seq: u64,
    pub(crate) grid: bool,
    pub(crate) loading: bool,
    pub(crate) columns: u64,
    pub(crate) input: String,
    pub(crate) depth: u64,
    pub(crate) topic: String,
    pub(crate) items: Vec<Item>,
    pub(crate) detail: String,
    pub(crate) placeholder: String,
    pub(crate) message: String,
    pub(crate) style: String,
    pub(crate) title: String,
    pub(crate) view: String,
    pub(crate) form: bool,
    pub(crate) selected: u64,
    pub(crate) groups: Vec<String>,
    pub(crate) choices: Vec<String>,
    pub(crate) choice: u64,
    pub(crate) error: String,
    pub(crate) done: bool,
    pub(crate) hide: bool,
    /// Puts `input` in the search field, also when the page is the same.
    pub(crate) reset: bool,
    /// Selects `selected`, also when another row was.
    pub(crate) jump: bool,
    /// The titles of the buttons on a toast.
    pub(crate) buttons: Vec<String>,
    pub(crate) cancel: String,
    pub(crate) icon: String,
    pub(crate) remember: bool,
    pub(crate) concealed: bool,
    pub(crate) more: bool,
    pub(crate) installed: bool,
    pub(crate) id: String,
    pub(crate) secret: bool,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct ExtensionView {
    pub(crate) title: String,
    pub(crate) data: String,
    pub(crate) detail: String,
    pub(crate) detail_ready: bool,
    pub(crate) form: bool,
    pub(crate) waiting_without_page: bool,
    /// Whether the command has shown anything yet.
    pub(crate) drawn: bool,
    pub(crate) pending: bool,
    pub(crate) choices: Vec<String>,
    pub(crate) choice: u64,
    pub(crate) secret: bool,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct Question {
    pub(crate) id: String,
    pub(crate) title: String,
    pub(crate) message: String,
    pub(crate) verb: String,
    pub(crate) cancel: String,
    /// A picture as the bridge describes it, in JSON.
    pub(crate) icon: String,
    pub(crate) destructive: bool,
    /// Whether the dialog offers not to ask again.
    pub(crate) remember: bool,
}

/// JSON text for a value inside a bridge request.
pub(crate) fn encode<T: Serialize + ?Sized>(value: &T) -> String {
    serde_json::to_string(value).expect("strings, lists and string maps always encode as JSON")
}

/// Decodes a reply. Extensions can cut text through an emoji, which leaves half of a surrogate
/// pair that serde_json refuses, so such halves become U+FFFD.
fn decode(line: &str) -> serde_json::Result<Reply> {
    serde_json::from_str(line).or_else(|error| match mend_surrogates(line) {
        Cow::Owned(mended) => serde_json::from_str(&mended),
        Cow::Borrowed(_) => Err(error),
    })
}

fn mend_surrogates(line: &str) -> Cow<'_, str> {
    let unit = |at: usize| {
        let digits = line.get(at..at + 6)?.strip_prefix("\\u")?;
        u16::from_str_radix(digits, 16).ok()
    };
    let mut out = String::new();
    let mut copied = 0;
    let mut at = 0;
    while let Some(offset) = line[at..].find('\\') {
        at += offset;
        match unit(at) {
            Some(0xD800..=0xDBFF) if matches!(unit(at + 6), Some(0xDC00..=0xDFFF)) => at += 12,
            Some(0xD800..=0xDFFF) => {
                out.push_str(&line[copied..at]);
                out.push_str("\\ufffd");
                at += 6;
                copied = at;
            }
            Some(_) => at += 6,
            // Skip the escaped character too, so an escaped backslash starts nothing.
            None => at += 1 + line[at + 1..].chars().next().map_or(0, char::len_utf8),
        }
    }
    if copied == 0 {
        return Cow::Borrowed(line);
    }
    out.push_str(&line[copied..]);
    Cow::Owned(out)
}

pub(crate) fn request_list(s: &mut State) {
    s.listing = true;
    s.outbox.push(r#"{"op":"list"}"#.to_owned());
}

/// A form draws its own controls, so its only row stands for what submits it.
pub(crate) fn extension_rows(response: &Reply) -> Vec<Row> {
    if response.form {
        let labels: Vec<String> = response
            .items
            .iter()
            .filter(|item| item.id.starts_with("form-action-"))
            .map(|item| item.title.clone())
            .collect();
        if labels.is_empty() {
            return Vec::new();
        }
        return vec![Row {
            id: "form".to_owned(),
            title: response.title.clone(),
            kind: Kind::Result,
            actions: labels,
            ..Row::default()
        }];
    }
    response
        .items
        .iter()
        .enumerate()
        .map(|(i, item)| Row {
            id: item.id.clone(),
            title: item.title.clone(),
            subtitle: item.subtitle.clone(),
            kind: Kind::Result,
            icon: item.icon.clone(),
            actions: item.actions.clone(),
            group: response.groups.get(i).cloned().unwrap_or_default(),
            ..Row::default()
        })
        .collect()
}

pub(crate) fn select_extension_row(s: &mut State, before: u64) {
    if s.page == Page::Plugin && s.selected != before && !s.view.pending {
        push_selection(s);
    }
}

fn push_selection(s: &mut State) {
    s.outbox
        .push(format!(r#"{{"op":"select","index":{}}}"#, s.selected));
}

pub(crate) fn receive(s: &mut State, line: &str) {
    let was_changed = s.changed;
    s.changed = true;
    let Ok(response) = decode(line) else {
        s.listing = false;
        s.store_busy = false;
        s.market_busy = false;
        s.plugin_loading = false;
        toast(s, Tone::Failure, "Unexpected extension response");
        return;
    };
    match response.topic.as_str() {
        "market" | "artwork" | "release" => {
            market_response(s, &response);
            return;
        }
        "updates" => {
            updates_response(s, response);
            return;
        }
        "store" => {
            store_response(s, response);
            return;
        }
        topic if topic.starts_with("vault-") => {
            vault_response(s, &response);
            return;
        }
        "ocr" => {
            finish_ocr(s, &response.text, &response.error);
            return;
        }
        "answer" => {
            if s.page == Page::Ask && s.asking && !s.ask_direct && response.seq == s.ask_id {
                finish_ask(s, &response.text, &response.error);
            }
            return;
        }
        _ => {}
    }
    s.changed = was_changed;
    if background_reply(s, &response) {
        return;
    }
    s.changed = true;
    if s.listing && !response.done {
        list_response(s, response);
        return;
    }
    if s.page != Page::Plugin && response.id.is_empty() {
        return;
    }
    match response.topic.as_str() {
        "toast" => plugin_toast(s, &response),
        "detail" => {
            s.changed = was_changed;
            if response.selected == s.selected {
                s.view.detail = mend_surrogates(&response.view).into_owned();
                s.view.detail_ready = true;
            }
        }
        "confirm" => {
            s.question = Some(Question {
                destructive: response.style == "destructive",
                id: response.id,
                title: response.title,
                message: response.message,
                verb: response.text,
                cancel: response.cancel,
                icon: response.icon,
                remember: response.remember,
            });
        }
        "paste" => s.paste_pending = response.text,
        "copy" => s.copy_pending = response.text,
        // Without a global shortcut nothing could bring the launcher back.
        "hide" => {
            if s.page == Page::Plugin && s.hotkey {
                dismiss(s);
            }
        }
        "copy-file" | "paste-file" => {
            s.file_paste = response.topic == "paste-file";
            s.file_concealed = response.concealed;
            s.file_pending = response.text;
        }
        "auth" => {
            s.auth_url = response.text;
            s.auth_scheme = response.style;
        }
        "auth-open" => s.auth = true,
        "auth-close" => s.auth = false,
        _ if s.page == Page::Plugin => page_response(s, &response),
        _ => {}
    }
}

fn store_response(s: &mut State, response: Reply) {
    s.store_busy = false;
    s.products = response.items;
    if !response.error.is_empty() {
        toast(s, Tone::Failure, &response.error);
    } else if !response.message.is_empty() {
        toast(s, Tone::Success, &response.message);
    }
    refresh_store(s);
    if !s.listing {
        request_list(s);
    }
}

fn list_response(s: &mut State, response: Reply) {
    s.listing = false;
    let found = response
        .items
        .into_iter()
        .map(|item| Row {
            id: item.id,
            title: item.title,
            subtitle: if item.note.is_empty() {
                item.subtitle.clone()
            } else {
                item.note
            },
            kind: Kind::Extension,
            icon: item.icon,
            keywords: item.subtitle,
            fields: item.fields,
            no_view: item.mode == "no-view",
            bar: item.mode == "menu-bar",
            every: item.interval,
            ..Row::default()
        })
        .collect();
    adopt(s, found);
    match s.page {
        Page::Home => refresh(s),
        Page::Extensions | Page::Product => refresh_in_place(s),
        _ => {}
    }
    if !response.error.is_empty() {
        toast(s, Tone::Failure, &response.error);
    }
}

/// Shows what a running command drew, or goes home when it finished.
fn page_response(s: &mut State, response: &Reply) {
    if response.done || response.depth < s.depth {
        s.leave_due = 0;
    }
    if response.done {
        s.hide |= response.hide;
        s.plugin.clear();
        navigate(s, Page::Home);
    } else {
        let previous = if response.depth == s.depth && !s.view.pending && !response.jump {
            s.rows.get(s.selected as usize).map(|row| row.id.clone())
        } else {
            None
        };
        s.rows = extension_rows(response);
        s.selected = previous
            .and_then(|id| s.rows.iter().position(|row| row.id == id))
            .map_or(response.selected, |i| i as u64);
        if s.selected >= s.rows.len() as u64 {
            s.selected = 0;
        }
        s.view = ExtensionView {
            title: response.title.clone(),
            data: mend_surrogates(&response.view).into_owned(),
            form: response.form,
            choices: response.choices.clone(),
            choice: response.choice,
            secret: response.secret,
            drawn: true,
            ..ExtensionView::default()
        };
        if response.depth != s.depth || response.reset {
            s.query = response.input.clone();
        }
        s.depth = response.depth;
        s.plugin_loading = response.loading && response.error.is_empty();
        s.columns = match response.columns {
            _ if !response.grid => 0,
            columns @ 2..=8 => columns,
            _ => 4,
        };
        s.detail = if response.form && !s.rows.is_empty() {
            String::new()
        } else {
            response.detail.clone()
        };
        s.placeholder = response.placeholder.clone();
        if s.selected != response.selected && s.selected < s.rows.len() as u64 && !s.view.form {
            push_selection(s);
        }
    }
    s.status.clear();
    plugin_toast(s, response);
    if response.done {
        // Unless the command says next that it goes on.
        orphan_toast(s);
    }
}

#[cfg(test)]
mod tests {
    use super::{decode, receive};
    use crate::app::state::{Page, State};

    #[test]
    fn halved_emoji_become_replacement_characters() {
        let text = |line: &str| decode(line).map(|reply| reply.text).ok();
        assert_eq!(text(r#"{"text":"a\ud83d"}"#).as_deref(), Some("a\u{fffd}"));
        assert_eq!(
            text(r#"{"text":"a\udc00b"}"#).as_deref(),
            Some("a\u{fffd}b")
        );
        assert_eq!(
            text(r#"{"text":"\ud83d\ud83d\ude00"}"#).as_deref(),
            Some("\u{fffd}😀")
        );
        assert_eq!(
            text(r#"{"text":"\\ud83d \ud83d\u0041"}"#).as_deref(),
            Some("\\ud83d \u{fffd}A")
        );
        assert_eq!(text(r#"{"text":"\ud83d","seq":null}"#), None);
    }

    #[test]
    fn a_form_is_one_row_with_what_submits_it() {
        let mut s = State {
            page: Page::Plugin,
            ..State::default()
        };
        receive(
            &mut s,
            r#"{"form":true,"title":"New Issue","detail":"About","items":[{"id":"name","title":"Name","actions":["Edit"]},{"id":"form-action-0","title":"Create"},{"id":"form-action-1","title":"Clear"}]}"#,
        );
        assert_eq!(s.rows.len(), 1);
        assert_eq!(s.rows[0].id, "form");
        assert_eq!(s.rows[0].actions, ["Create", "Clear"]);
    }

    #[test]
    fn halved_emoji_leave_the_page_readable() {
        let mut s = State {
            page: Page::Plugin,
            ..State::default()
        };
        let half = r#"{\"title\":\"a\\ud83d\"}"#;
        receive(&mut s, &format!(r#"{{"view":"{half}"}}"#));
        assert_eq!(s.view.data, r#"{"title":"a\ufffd"}"#);
        receive(
            &mut s,
            &format!(r#"{{"topic":"detail","selected":0,"view":"{half}"}}"#),
        );
        assert_eq!(s.view.detail, r#"{"title":"a\ufffd"}"#);
    }
}
