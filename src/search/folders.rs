use std::fs::{self, DirEntry, FileType};
use std::io;

use crate::app::native::path_in;
use crate::app::state::State;
use crate::search::catalog::{Kind, Row};
use crate::search::files::schedule_search;

pub(crate) struct Entry {
    pub(crate) name: String,
    /// The entry itself: a link stays a link.
    pub(crate) kind: FileType,
    pub(crate) hidden: bool,
}

/// What `dir` holds, sorted by name, without names that aren't UTF-8.
pub(crate) fn list_folder(dir: &str) -> io::Result<Vec<Entry>> {
    let mut entries = Vec::new();
    for entry in fs::read_dir(dir)? {
        let entry = entry?;
        let Ok(kind) = entry.file_type() else {
            continue;
        };
        let hidden = is_hidden(&entry);
        if let Ok(name) = entry.file_name().into_string() {
            entries.push(Entry { name, kind, hidden });
        }
    }
    entries.sort_by(|a, b| a.name.cmp(&b.name));
    Ok(entries)
}

#[cfg(windows)]
fn is_hidden(entry: &DirEntry) -> bool {
    use std::os::windows::fs::MetadataExt;

    const FILE_ATTRIBUTE_HIDDEN: u32 = 2;
    entry
        .metadata()
        .is_ok_and(|data| data.file_attributes() & FILE_ATTRIBUTE_HIDDEN != 0)
}

#[cfg(not(windows))]
fn is_hidden(_: &DirEntry) -> bool {
    false
}

pub(crate) fn read_folder(s: &mut State) {
    s.reload_files = false;
    s.file_revision += 1;
    s.file_due = 0;
    s.found.clear();
    s.files.clear();
    s.status.clear();
    let Ok(entries) = list_folder(&s.dir) else {
        s.status = "Can’t read this folder".into();
        s.rows.clear();
        return;
    };
    for entry in entries {
        if entry.name.starts_with('.') || entry.hidden {
            continue;
        }
        let folder = entry.kind.is_dir() && !entry.name.ends_with(".app");
        s.files.push(Row {
            id: path_in(&s.dir, &entry.name),
            title: entry.name,
            kind: if folder { Kind::Folder } else { Kind::File },
            icon: if folder { "folder" } else { "file-text" }.into(),
            ..Row::default()
        });
    }
    schedule_search(s);
    if let Some(at) = s.rows.iter().position(|row| row.id == s.restore_file) {
        s.selected = at as u64;
    }
    if s.file_due == 0 {
        s.restore_file.clear();
    }
    if s.query.is_empty() && s.files.len() > 200 {
        s.status = "Showing first 200 · Type to search".into();
    }
}
