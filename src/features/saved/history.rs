use std::env;
use std::path::Path;

use base64::Engine as _;
use base64::engine::general_purpose::STANDARD;
use serde::{Deserialize, Serialize};
use serde_json::json;

use crate::app::jobs::{Job, helper_path, request_job};
use crate::app::native::{self, on_windows};
use crate::app::navigation::refresh;
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, settle, toast};
use crate::extensions::protocol::Reply;
use crate::features::saved::clipboard::{HISTORY_LIMIT, MEDIA_PREFIX, clip_received};
use crate::search::catalog::{Kind, Row};

/// The native clipboard kind of a PNG image.
const IMAGE: u32 = 3;

/// The native clipboard kind of a list of file paths, one per line.
const FILES: u32 = 4;

/// Largest single image or file list, in bytes.
const MAX_MEDIA_BYTES: usize = 4_194_304;

/// How much encoded media the history holds before it drops old entries.
const MAX_MEDIA_TOTAL: usize = 22_000_000;

/// A serial above this means the archive wasn't written by Bloodcast.
const MAX_SERIAL: u64 = 1_000_000_000_000;

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct Media {
    pub(crate) id: String,
    pub(crate) kind: u32,
    pub(crate) data: String,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct Archive {
    pub(crate) recent: Vec<String>,
    pub(crate) pins: Vec<String>,
    pub(crate) media: Vec<Media>,
    pub(crate) serial: u64,
}

pub(crate) fn prune_media(s: &mut State) {
    s.media
        .retain(|item| s.clips.contains(&item.id) || s.pinned_clips.contains(&item.id));
}

pub(crate) fn media_received(s: &mut State, kind: u32, bytes: &[u8]) {
    if !s.settings.history
        || !matches!(kind, IMAGE | FILES)
        || bytes.len() > MAX_MEDIA_BYTES
        || bytes.is_empty()
    {
        return;
    }
    let data = if kind == IMAGE {
        STANDARD.encode(bytes)
    } else {
        String::from_utf8_lossy(bytes).into_owned()
    };
    let existing = s
        .media
        .iter()
        .find(|item| item.kind == kind && item.data == data)
        .map(|item| item.id.clone());
    if let Some(existing) = existing {
        clip_received(s, &existing);
        return;
    }
    let mut total = data.len() + s.media.iter().map(|item| item.data.len()).sum::<usize>();
    while total > MAX_MEDIA_TOTAL {
        let Some(at) = s
            .media
            .iter()
            .position(|item| !s.pinned_clips.contains(&item.id))
        else {
            s.status = "Unpin an image to save more".into();
            return;
        };
        let dropped = s.media.remove(at);
        total -= dropped.data.len();
        s.clips.retain(|id| *id != dropped.id);
    }
    s.media_serial += 1;
    let id = format!("{MEDIA_PREFIX}{}", s.media_serial);
    s.media.push(Media {
        id: id.clone(),
        kind,
        data,
    });
    clip_received(s, &id);
}

pub(crate) fn media_row(item: &Media, pinned: bool) -> Row {
    let image = item.kind == IMAGE;
    let kb = (item.data.len() * 3).div_ceil(4096);
    let extra = if image {
        "Recognize Text"
    } else {
        "Copy File Paths"
    };
    let actions = [
        "Copy to Clipboard",
        if pinned { "Unpin Entry" } else { "Pin Entry" },
        extra,
        "Delete Entry",
        "Delete All Entries…",
    ]
    .map(String::from)
    .to_vec();
    let (title, info, preview) = if image {
        (
            format!("Image · {kb} KB"),
            format!("PNG  ·  {kb} KB"),
            String::new(),
        )
    } else {
        let name = item
            .data
            .lines()
            .next()
            .and_then(|path| Path::new(path).file_name())
            .map_or_else(
                || "Files".to_owned(),
                |name| name.to_string_lossy().into_owned(),
            );
        (
            name,
            format!("{} paths", item.data.lines().count()),
            item.data.clone(),
        )
    };
    Row {
        id: item.id.clone(),
        title,
        subtitle: if image { "Images" } else { "Files" }.into(),
        kind: Kind::Clip,
        icon: if image { "image" } else { "file-text" }.into(),
        info,
        preview,
        actions,
        group: if pinned { "Pinned" } else { "Recent" }.into(),
        ..Row::default()
    }
}

pub(crate) fn preview_media(s: &State, id: &str) {
    let image = s
        .media
        .iter()
        .find(|item| item.id == id && item.kind == IMAGE);
    if let Some(bytes) = image.and_then(|item| STANDARD.decode(&item.data).ok()) {
        native::thumbnail(&bytes);
    }
}

pub(crate) fn finish_ocr(s: &mut State, text: &str, error: &str) {
    s.ocr_busy = false;
    s.changed = true;
    settle(s);
    if s.page != Page::Clipboard || !s.settings.history {
        return;
    }
    if text.is_empty() {
        toast(s, Tone::Failure, error);
        return;
    }
    s.rows = vec![Row {
        id: text.to_owned(),
        title: "Recognized Text".into(),
        preview: text.to_owned(),
        kind: Kind::Copy,
        icon: "scan".into(),
        ..Row::default()
    }];
    s.selected = 0;
    s.status = "Recognized Text".into();
}

pub(crate) fn media_action(s: &mut State, id: &str, label: &str) {
    let Some(item) = s.media.iter().find(|item| item.id == id).cloned() else {
        return;
    };
    if label == "Recognize Text" {
        recognize_text(s, &item);
        return;
    }
    let copied = if label == "Copy File Paths" {
        native::copy(item.data.as_bytes())
    } else if item.kind == FILES {
        native::copy_rich(FILES, item.data.as_bytes())
    } else {
        match STANDARD.decode(&item.data) {
            Ok(bytes) if !bytes.is_empty() => native::copy_rich(IMAGE, &bytes),
            _ => 0,
        }
    };
    if copied == 1 {
        s.hide = s.hotkey;
    } else {
        toast(s, Tone::Failure, "Couldn’t copy this entry");
    }
}

fn recognize_text(s: &mut State, item: &Media) {
    s.ocr_busy = true;
    toast(s, Tone::Working, "Recognizing text…");
    let helper = helper_path("Assistant");
    let argv = if !helper.is_empty() {
        vec![helper, "ocr".into()]
    } else if on_windows() {
        let own = env::current_exe()
            .map(|path| path.to_string_lossy().into_owned())
            .unwrap_or_default();
        vec![own, "--helper".into(), "ocr".into()]
    } else {
        s.outbox
            .push(json!({ "op": "ocr", "png": item.data }).to_string());
        return;
    };
    let input = STANDARD.decode(&item.data).unwrap_or_default();
    request_job(
        s,
        Job {
            kind: "ocr".into(),
            argv,
            input,
            note: item.id.clone(),
            ..Job::default()
        },
    );
}

pub(crate) fn clear_vault(s: &mut State) {
    s.vault_ready = false;
    s.vault_dirty = false;
    s.settings.encrypted = false;
    s.save = true;
    s.vault_pending = "vault-clear".into();
    s.outbox.push(r#"{"op":"vault-clear"}"#.into());
}

pub(crate) fn load_vault(s: &mut State) {
    s.vault_pending = "vault-load".into();
    s.outbox.push(r#"{"op":"vault-load"}"#.into());
}

pub(crate) fn toggle_vault(s: &mut State) {
    if !s.vault_pending.is_empty() {
        toast(s, Tone::Info, "Waiting for the system keyring");
        return;
    }
    if s.settings.encrypted || s.clear_failed {
        let confirmed = native::confirm(
            b"Remove saved clipboard history?",
            b"Delete the encrypted archive and its key. Current entries will remain in memory until you turn off history.",
            b"Remove Archive",
            1,
        );
        if confirmed == 1 {
            clear_vault(s);
        }
        return;
    }
    let confirmed = native::confirm(
        b"Save encrypted clipboard history?",
        b"Keep copied text, images and file paths on this device across restarts. The encryption key will be stored in the system keyring. This also enables clipboard history.",
        b"Enable",
        0,
    );
    if confirmed == 1 {
        s.settings.history = true;
        toast(s, Tone::Working, "Opening encrypted history…");
        load_vault(s);
    }
}

pub(crate) fn save_vault(s: &mut State) {
    if !s.vault_ready || !s.vault_dirty || !s.vault_pending.is_empty() || !s.settings.history {
        return;
    }
    let value = Archive {
        recent: s.clips.clone(),
        pins: s.pinned_clips.clone(),
        media: s.media.clone(),
        serial: s.media_serial,
    };
    let Ok(payload) = serde_json::to_string(&value) else {
        return;
    };
    s.vault_pending = "vault-save".into();
    s.vault_dirty = false;
    s.outbox
        .push(json!({ "op": "vault-save", "payload": payload }).to_string());
}

pub(crate) fn vault_response(s: &mut State, response: &Reply) {
    if s.vault_pending != response.topic {
        return;
    }
    s.vault_pending.clear();
    if response.topic == "vault-clear" {
        s.clear_failed = !response.error.is_empty();
    }
    if !response.error.is_empty() {
        s.vault_ready = false;
        toast(s, Tone::Failure, &response.error);
        return;
    }
    match response.topic.as_str() {
        "vault-load" => {
            settle(s);
            if !s.settings.history {
                return;
            }
            if !response.payload.is_empty() && !restore_archive(s, &response.payload) {
                return;
            }
            s.vault_ready = true;
            s.vault_dirty = response.payload.is_empty();
            if !s.vault_dirty {
                s.settings.encrypted = true;
                s.save = true;
            }
        }
        "vault-save" if !s.settings.encrypted => {
            s.settings.encrypted = true;
            toast(s, Tone::Success, "Encrypted history enabled");
            s.save = true;
        }
        "vault-clear" => toast(s, Tone::Success, "Saved history removed"),
        _ => {}
    }
    if matches!(s.page, Page::Home | Page::Clipboard) {
        refresh(s);
    }
}

/// Replaces the history with a saved archive. Reports an unusable one and returns false.
fn restore_archive(s: &mut State, payload: &str) -> bool {
    let Ok(archive) = serde_json::from_str::<Archive>(payload) else {
        toast(
            s,
            Tone::Failure,
            "Saved history is unreadable. No entries overwritten.",
        );
        return false;
    };
    if archive.serial > MAX_SERIAL
        || archive.recent.len() > HISTORY_LIMIT
        || archive.pins.len() > HISTORY_LIMIT
    {
        toast(s, Tone::Failure, "Saved history is invalid");
        return false;
    }
    s.media = archive.media;
    s.media_serial = archive.serial;
    s.clips = archive.recent;
    s.pinned_clips = archive.pins;
    if s.page == Page::Clipboard {
        refresh(s);
    }
    true
}
