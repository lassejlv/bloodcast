use std::fs::{self, DirBuilder};
use std::io;
use std::time::{SystemTime, UNIX_EPOCH};

use chrono::Local;

use crate::app::commands::open_path;
use crate::app::jobs::write_atomic;
use crate::app::native::{self, flag, path_in};
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State, Window};
use crate::app::text::{compact, text_info};
use crate::app::toasts::{Tone, toast};
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::rank_previews;

/// Larger files in the notes folder aren't listed.
const MAX_NOTE_BYTES: u64 = 1_048_576;

pub(crate) fn note_path(s: &State, id: &str) -> String {
    path_in(&path_in(&s.data, "notes"), id)
}

/// Whether anything stands at `path`, counting a dangling symlink.
pub(crate) fn exists(path: &str) -> io::Result<bool> {
    match fs::symlink_metadata(path) {
        Ok(_) => Ok(true),
        Err(e)
            if matches!(
                e.kind(),
                io::ErrorKind::NotFound | io::ErrorKind::NotADirectory
            ) =>
        {
            Ok(false)
        }
        Err(e) => Err(e),
    }
}

/// Nanoseconds since 1970, used to name new notes and shortcuts.
pub(crate) fn wall_ns() -> u128 {
    since_epoch(SystemTime::now())
}

fn since_epoch(time: SystemTime) -> u128 {
    time.duration_since(UNIX_EPOCH)
        .map_or(0, |elapsed| elapsed.as_nanos())
}

pub(crate) fn read_notes(s: &mut State) {
    s.notes.clear();
    let mut names: Vec<String> = fs::read_dir(path_in(&s.data, "notes"))
        .into_iter()
        .flatten()
        .flatten()
        .filter(|entry| entry.file_type().is_ok_and(|kind| kind.is_file()) && !is_hidden(entry))
        .filter_map(|entry| entry.file_name().into_string().ok())
        .filter(|name| name.ends_with(".md"))
        .collect();
    names.sort_unstable();
    s.notes = names
        .into_iter()
        .filter_map(|name| read_note(s, name))
        .collect();
    s.notes.sort_by_key(|note| std::cmp::Reverse(note.priority));
}

#[cfg(windows)]
fn is_hidden(entry: &fs::DirEntry) -> bool {
    use std::os::windows::fs::MetadataExt;

    const FILE_ATTRIBUTE_HIDDEN: u32 = 2;
    entry
        .metadata()
        .is_ok_and(|data| data.file_attributes() & FILE_ATTRIBUTE_HIDDEN != 0)
}

#[cfg(not(windows))]
fn is_hidden(_entry: &fs::DirEntry) -> bool {
    false
}

fn read_note(s: &State, name: String) -> Option<Row> {
    let path = note_path(s, &name);
    let stat = fs::metadata(&path).ok()?;
    if stat.len() > MAX_NOTE_BYTES {
        return None;
    }
    let content = fs::read_to_string(&path).ok()?;
    let first = content.split('\n').next().unwrap_or_default().trim_ascii();
    let title = match first.strip_prefix("# ").unwrap_or(first).trim_ascii() {
        "" => "Untitled Note",
        title => title,
    };
    let pinned = s.settings.pinned_notes.contains(&name);
    let actions = [
        "Open Note",
        "Copy Note",
        if pinned { "Unpin Note" } else { "Pin Note" },
        "Duplicate Note",
        "Show in Folder",
        "Delete Note…",
    ];
    Some(Row {
        id: name,
        title: compact(title, 140),
        kind: Kind::Note,
        group: if pinned { "Pinned" } else { "Notes" }.into(),
        icon: if pinned { "pin" } else { "note" }.into(),
        info: text_info(&content),
        actions: actions.map(String::from).to_vec(),
        priority: stat
            .modified()
            .map_or(0, |at| u64::try_from(since_epoch(at)).unwrap_or(u64::MAX)),
        preview: content,
        ..Row::default()
    })
}

pub(crate) fn note_rows(s: &State) -> Vec<Row> {
    let (pinned, others): (Vec<Row>, Vec<Row>) = s
        .notes
        .iter()
        .cloned()
        .partition(|note| note.group == "Pinned");
    let mut rows = pinned;
    if s.filter != 1 {
        rows.extend(others);
    }
    let mut hits = rank_previews(rows, &s.query);
    hits.push(Row {
        id: "create".into(),
        title: "Create Note".into(),
        icon: "pen".into(),
        group: "Actions".into(),
        preview: "Use the first line for the title. Search finds text anywhere in a note.".into(),
        info: "Saved locally as Markdown".into(),
        ..Row::default()
    });
    hits
}

pub(crate) fn edit_note(s: &mut State, id: &str, content: &str) {
    s.editing = id.to_owned();
    s.original = content.to_owned();
    s.window = Window::Editor;
    s.visible = false;
    native::show(0);
    native::editor(content.as_bytes(), flag(id.is_empty()));
}

pub(crate) fn unoccupied(s: &State, stem: &str) -> io::Result<String> {
    let mut id = format!("{stem}.md");
    let mut serial: u64 = 1;
    while exists(&note_path(s, &id))? {
        id = format!("{stem}-{serial}.md");
        serial += 1;
    }
    Ok(id)
}

/// Creates a folder only this user can open.
fn create_private_dir(path: &str) -> io::Result<()> {
    #[cfg_attr(not(unix), expect(unused_mut, reason = "only Unix sets a mode"))]
    let mut builder = DirBuilder::new();
    #[cfg(unix)]
    std::os::unix::fs::DirBuilderExt::mode(&mut builder, 0o700);
    builder.create(path)
}

pub(crate) fn save_note(s: &mut State, content: &str) -> io::Result<()> {
    let folder = path_in(&s.data, "notes");
    if !exists(&folder)? {
        create_private_dir(&folder)?;
    }
    let conflicting = !s.editing.is_empty()
        && fs::read_to_string(note_path(s, &s.editing)).unwrap_or_default() != s.original;
    if s.editing.is_empty() || conflicting {
        s.editing = unoccupied(s, &format!("note-{}", wall_ns()))?;
    }
    write_atomic(&note_path(s, &s.editing), content.as_bytes())?;
    read_notes(s);
    navigate(s, Page::Notes);
    if let Some(at) = s.rows.iter().position(|row| row.id == s.editing) {
        s.selected = at as u64;
    }
    if conflicting {
        toast(
            s,
            Tone::Info,
            "The original changed. Saved a separate copy.",
        );
    }
    Ok(())
}

pub(crate) fn notes_command(s: &mut State, id: &str) {
    if id != "create" {
        read_notes(s);
    }
    match id {
        "notes" => navigate(s, Page::Notes),
        "daily" => {
            let date = Local::now().format("%Y-%m-%d").to_string();
            match s.notes.iter().find(|note| note.title == date).cloned() {
                Some(today) => edit_note(s, &today.id, &today.preview),
                None => edit_note(s, "", &format!("# {date}\n\n")),
            }
        }
        "toggle-notes" if !s.notes.is_empty() => {
            let latest = s.notes[0].clone();
            edit_note(s, &latest.id, &latest.preview);
        }
        _ => {
            let text = if s.page == Page::Notes {
                s.query.clone()
            } else {
                String::new()
            };
            edit_note(s, "", &text);
        }
    }
}

pub(crate) fn note_action(s: &mut State, row: &Row, label: &str) {
    let path = note_path(s, &row.id);
    match label {
        "Open Note" => {
            edit_note(s, &row.id, &row.preview);
            return;
        }
        "Duplicate Note" => {
            edit_note(s, "", &row.preview);
            return;
        }
        "Copy Note" => {
            if native::copy(row.preview.as_bytes()) == 1 {
                s.hide = s.hotkey;
            } else {
                toast(s, Tone::Failure, "Couldn’t copy note");
            }
            return;
        }
        "Show in Folder" => {
            if open_path(&path, false, true) {
                s.hide = true;
            } else {
                toast(s, Tone::Failure, "Couldn’t open folder");
            }
            return;
        }
        "Delete Note…" => {
            let message = format!("“{}” will be permanently deleted.", row.title);
            if native::confirm(b"Delete this note?", message.as_bytes(), b"Delete Note", 1) == 0 {
                return;
            }
            if fs::read_to_string(&path).unwrap_or_default() != row.preview {
                toast(s, Tone::Failure, "The note changed. Reopen Search Notes.");
                return;
            }
            if fs::remove_file(&path).is_err() {
                toast(s, Tone::Failure, "Couldn’t delete note");
                return;
            }
        }
        _ => {}
    }
    s.settings.pinned_notes.retain(|id| *id != row.id);
    if label == "Pin Note" {
        s.settings.pinned_notes.push(row.id.clone());
    }
    s.save = true;
    read_notes(s);
    refresh(s);
}
