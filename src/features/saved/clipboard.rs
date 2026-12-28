use crate::app::commands::{open_path, paste};
use crate::app::filters::filter_label;
use crate::app::native;
use crate::app::navigation::refresh;
use crate::app::state::{Page, State};
use crate::app::text::{compact, text_info};
use crate::app::toasts::{Tone, toast};
use crate::features::saved::history::{media_action, media_row, prune_media, toggle_vault};
use crate::features::saved::notes::edit_note;
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::{rank_previews, remember};

/// How many recent and how many pinned entries the history keeps.
pub(crate) const HISTORY_LIMIT: usize = 50;

/// Longest text kept in the history, in bytes.
const MAX_CLIP_BYTES: usize = 32768;

/// Starts the id of an image or file entry. Copied text with a NUL never reaches the history.
pub(crate) const MEDIA_PREFIX: &str = "\0media:";

pub(crate) fn clip_type(text: &str) -> String {
    let t = text.trim_ascii();
    let category = if t.starts_with("https://") || t.starts_with("http://") {
        "Links"
    } else if t.contains('@') && t.contains('.') && !t.contains(' ') && !t.contains('\n') {
        "Emails"
    } else if let Some(digits) = t.strip_prefix('#')
        && matches!(digits.len(), 3 | 6 | 8)
        && digits.bytes().all(|b| b.is_ascii_hexdigit())
    {
        "Colors"
    } else {
        "Text"
    };
    category.to_owned()
}

pub(crate) fn clip_received(s: &mut State, clip: &str) {
    if !s.settings.history || clip == s.last_clip || clip.is_empty() || clip.len() > MAX_CLIP_BYTES
    {
        return;
    }
    s.last_clip = clip.to_owned();
    if !s.pinned_clips.iter().any(|pinned| pinned == clip) {
        remember(&mut s.clips, clip, HISTORY_LIMIT as u64);
    }
    prune_media(s);
    s.vault_dirty = true;
    if s.page == Page::Clipboard {
        let current = s.rows.get(s.selected as usize).map(|row| row.id.clone());
        refresh(s);
        if let Some(current) = current.filter(|id| !id.is_empty())
            && let Some(at) = s.rows.iter().position(|row| row.id == current)
        {
            s.selected = at as u64;
        }
        s.changed = true;
    }
}

pub(crate) fn clipboard_rows(s: &State) -> Vec<Row> {
    if !s.settings.history {
        return vec![Row {
            id: "history".into(),
            title: "Enable Clipboard History".into(),
            icon: "clipboard".into(),
            preview: "Remember up to 50 copied texts, images and file references in memory. Clipboard data may include passwords. Turn history off in Settings to clear it.".into(),
            info: "Off by default".into(),
            ..Row::default()
        }];
    }
    let mut list = Vec::new();
    let selected = filter_label(s);
    let shown = |category: &str| s.filter == 0 || selected == "Pinned" || selected == category;
    for pinned in [true, false] {
        if !pinned && selected == "Pinned" {
            continue;
        }
        let entries = if pinned { &s.pinned_clips } else { &s.clips };
        for text in entries {
            if text.starts_with(MEDIA_PREFIX) {
                if let Some(item) = s.media.iter().find(|item| item.id == *text) {
                    let row = media_row(item, pinned);
                    if shown(&row.subtitle) {
                        list.push(row);
                    }
                }
                continue;
            }
            let category = clip_type(text);
            if shown(&category) {
                list.push(text_row(s, text, category, pinned));
            }
        }
    }
    rank_previews(list, &s.query)
}

fn text_row(s: &State, text: &str, category: String, pinned: bool) -> Row {
    let link = category == "Links";
    let mut labels = Vec::new();
    if (s.capabilities & 16) != 0 {
        labels.push("Paste to Active App".to_owned());
    }
    labels.push("Copy to Clipboard".into());
    labels.push(if pinned { "Unpin Entry" } else { "Pin Entry" }.into());
    labels.push("Create Note".into());
    labels.push("Delete Entry".into());
    labels.push("Delete All Entries…".into());
    if link {
        labels.push("Open in Browser".into());
    }
    let glyph = if pinned {
        "pin"
    } else if link {
        "link"
    } else {
        "clipboard"
    };
    Row {
        id: text.to_owned(),
        title: compact(&text.replace('\n', " "), 96),
        subtitle: category,
        icon: glyph.into(),
        kind: Kind::Clip,
        preview: text.to_owned(),
        info: text_info(text),
        group: if pinned { "Pinned" } else { "Recent" }.into(),
        actions: labels,
        ..Row::default()
    }
}

pub(crate) fn clip_action(s: &mut State, row: &Row, label: &str) {
    if label.ends_with("Encrypted History…") {
        toggle_vault(s);
        return;
    }
    let media_label = matches!(
        label,
        "Copy to Clipboard" | "Recognize Text" | "Copy File Paths"
    );
    if media_label && row.id.starts_with(MEDIA_PREFIX) {
        media_action(s, &row.id, label);
        return;
    }
    match label {
        "Create Note" => {
            edit_note(s, "", &row.id);
            return;
        }
        "Paste to Active App" => {
            match paste(s, 0, row.id.as_bytes()) {
                1 => s.hide = true,
                2 => {}
                _ => toast(s, Tone::Failure, "Couldn’t paste. Use Copy to Clipboard."),
            }
            return;
        }
        "Copy to Clipboard" => {
            if native::copy(row.id.as_bytes()) == 1 {
                s.hide = s.hotkey;
            } else {
                toast(s, Tone::Failure, "Couldn’t copy text");
            }
            return;
        }
        "Open in Browser" => {
            if open_path(row.id.trim_ascii(), false, false) {
                s.hide = true;
            } else {
                toast(s, Tone::Failure, "Couldn’t open link");
            }
            return;
        }
        "Delete All Entries…" => {
            let confirmed = native::confirm(
                b"Delete all clipboard entries?",
                "This clears pinned and recent entries. Your system clipboard won’t change."
                    .as_bytes(),
                b"Delete All",
                1,
            );
            if confirmed == 0 {
                return;
            }
            s.clips.clear();
            s.pinned_clips.clear();
        }
        _ => {
            if label == "Pin Entry" && s.pinned_clips.len() >= HISTORY_LIMIT {
                toast(s, Tone::Failure, "Unpin an entry first");
                return;
            }
            s.clips.retain(|text| *text != row.id);
            s.pinned_clips.retain(|text| *text != row.id);
            if label == "Pin Entry" {
                remember(&mut s.pinned_clips, &row.id, HISTORY_LIMIT as u64);
            }
            if label == "Unpin Entry" {
                remember(&mut s.clips, &row.id, HISTORY_LIMIT as u64);
            }
        }
    }
    prune_media(s);
    s.vault_dirty = true;
    refresh(s);
}
