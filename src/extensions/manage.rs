//! The Extensions page and the actions that enable, configure and remove extensions.

use std::fs;

use serde::Serialize;

use crate::app::commands::open_path;
use crate::app::native::{self, path_in};
use crate::app::navigation::{navigate, refresh};
use crate::app::preferences::show_panel;
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::extensions::protocol::encode;
use crate::extensions::store::{update_extension, update_label, update_note};
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::{lower, rank};

#[derive(Debug, Clone, Default, Serialize)]
pub(crate) struct ManagedCommand {
    pub(crate) id: String,
    pub(crate) title: String,
    pub(crate) note: String,
    pub(crate) on: bool,
}

#[derive(Debug, Clone, Default, Serialize)]
pub(crate) struct ManagedExtension {
    pub(crate) id: String,
    pub(crate) title: String,
    pub(crate) icon: String,
    pub(crate) on: bool,
    pub(crate) commands: Vec<ManagedCommand>,
}

/// The folder part of a "folder/command" ID.
pub(crate) fn extension_folder(id: &str) -> String {
    folder_of(id).to_owned()
}

fn folder_of(id: &str) -> &str {
    id.split_once('/').map_or(id, |(folder, _)| folder)
}

fn is_disabled(s: &State, id: &str) -> bool {
    s.settings.disabled.iter().any(|item| item == id)
}

pub(crate) fn extension_on(s: &State, id: &str) -> bool {
    !is_disabled(s, id) && !is_disabled(s, folder_of(id))
}

/// Every installed command stays in `installed`. Only the enabled ones can be searched, scheduled
/// and run.
pub(crate) fn adopt(s: &mut State, rows: Vec<Row>) {
    s.catalog.retain(|row| row.kind != Kind::Extension);
    let enabled: Vec<Row> = rows
        .iter()
        .filter(|row| extension_on(s, &row.id))
        .cloned()
        .collect();
    s.catalog.extend(enabled);
    s.installed = rows;
    s.schedule_at = 0;
    s.managed = true;
}

pub(crate) fn managed_extensions(s: &State) -> Vec<ManagedExtension> {
    let mut list: Vec<ManagedExtension> = Vec::new();
    for row in &s.installed {
        let folder = folder_of(&row.id);
        let note = if row.bar {
            "Menu bar"
        } else if row.every > 0 {
            "Runs in the background"
        } else {
            ""
        };
        let command = ManagedCommand {
            id: row.id.clone(),
            title: row.title.clone(),
            note: note.to_owned(),
            on: !is_disabled(s, &row.id),
        };
        if let Some(entry) = list.iter_mut().find(|entry| entry.id == folder) {
            entry.commands.push(command);
        } else {
            list.push(ManagedExtension {
                id: folder.to_owned(),
                title: row.keywords.clone(),
                icon: row.icon.clone(),
                on: !is_disabled(s, folder),
                commands: vec![command],
            });
        }
    }
    list.sort_by_cached_key(|entry| lower(&entry.title));
    list
}

pub(crate) fn extension_title(s: &State, folder: &str) -> String {
    s.installed
        .iter()
        .find(|row| folder_of(&row.id) == folder)
        .map_or_else(|| folder.to_owned(), |row| row.keywords.clone())
}

pub(crate) fn reveal_label() -> String {
    if cfg!(target_os = "macos") {
        "Show in Finder"
    } else {
        "Show in Folder"
    }
    .to_owned()
}

fn toggle_label(entry: &ManagedExtension) -> String {
    if entry.on {
        "Disable Extension"
    } else {
        "Enable Extension"
    }
    .to_owned()
}

pub(crate) fn extension_rows_of(s: &State, entry: &ManagedExtension) -> Vec<Row> {
    let mut rows: Vec<Row> = Vec::new();
    for command in &s.installed {
        if folder_of(&command.id) != entry.id {
            continue;
        }
        let mut row = command.clone();
        row.group = "Commands".to_owned();
        if row.subtitle == row.keywords {
            row.subtitle.clear();
        }
        if !extension_on(s, &row.id) {
            row.info = "Disabled".to_owned();
            row.actions = vec!["Enable Command".to_owned()];
        }
        rows.push(row);
    }
    let update = update_label(s, &entry.id).map(|label| (label.to_owned(), "arrow-down-circle"));
    let choices = update.into_iter().chain([
        ("Configure Extension".to_owned(), "settings"),
        (toggle_label(entry), "power"),
        (reveal_label(), "folder"),
        ("Uninstall Extension…".to_owned(), "trash"),
    ]);
    rows.extend(choices.map(|(label, icon)| Row {
        id: format!("extension:{label}"),
        title: label.clone(),
        kind: Kind::Product,
        icon: icon.to_owned(),
        group: "Extension".to_owned(),
        actions: vec![label],
        ..Row::default()
    }));
    rows
}

pub(crate) fn manage_rows(s: &mut State) -> Vec<Row> {
    let list = managed_extensions(s);
    let rows = if let Some(entry) = list.iter().find(|entry| entry.id == s.extension) {
        extension_rows_of(s, entry)
    } else {
        s.extension.clear();
        let more = [
            ("store", "Store", "store"),
            ("directory", "Open Extensions Folder", "folder"),
            ("refresh", "Reload Extensions", "rotate-cw"),
        ];
        list.iter()
            .map(|entry| installed_row(s, entry))
            .chain(more.map(|(id, title, icon)| Row {
                id: id.to_owned(),
                title: title.to_owned(),
                icon: icon.to_owned(),
                group: "More".to_owned(),
                ..Row::default()
            }))
            .collect()
    };
    let mut rows = rank(&rows, &s.query, &s.settings, false);
    // A search mixes the sections, so it has no headings.
    if !s.query.trim_ascii().is_empty() {
        for row in &mut rows {
            row.group.clear();
        }
    }
    rows
}

fn installed_row(s: &State, entry: &ManagedExtension) -> Row {
    let titles: Vec<&str> = entry
        .commands
        .iter()
        .map(|command| command.title.as_str())
        .collect();
    Row {
        id: format!("extension:{}", entry.id),
        title: entry.title.clone(),
        kind: Kind::Product,
        icon: entry.icon.clone(),
        group: "Installed".to_owned(),
        subtitle: match titles.len() {
            1 => "1 command".to_owned(),
            count => format!("{count} commands"),
        },
        keywords: titles.join(" "),
        info: match update_note(s, &entry.id) {
            Some(note) => note,
            None if entry.on => "",
            None => "Disabled",
        }
        .to_owned(),
        actions: ["Show Commands"]
            .into_iter()
            .chain(update_label(s, &entry.id))
            .chain(["Configure Extension"])
            .map(String::from)
            .chain([
                toggle_label(entry),
                reveal_label(),
                "Uninstall Extension…".to_owned(),
            ])
            .collect(),
        ..Row::default()
    }
}

pub(crate) fn manages(row: &Row, label: &str) -> bool {
    if label == "Manage Extension" {
        return true;
    }
    match row.kind {
        Kind::Product => row.id.starts_with("extension:"),
        Kind::Extension => matches!(
            label,
            "Enable Command" | "Disable Command" | "Uninstall Extension…"
        ),
        _ => false,
    }
}

pub(crate) fn manage_action(s: &mut State, row: &Row, label: &str) {
    let folder = if !row.id.starts_with("extension:") {
        extension_folder(&row.id)
    } else if s.extension.is_empty() {
        row.id.replace("extension:", "")
    } else {
        s.extension.clone()
    };
    match label {
        "Show Commands" | "Manage Extension" => {
            if s.page != Page::Extensions {
                navigate(s, Page::Extensions);
            }
            s.extension = folder;
            s.query.clear();
            refresh(s);
        }
        "Configure Extension" => configure_extension(s, &folder),
        "Enable Extension" | "Disable Extension" => {
            set_extension(s, &folder, label == "Enable Extension");
        }
        "Enable Command" | "Disable Command" => {
            set_extension(s, &row.id, label == "Enable Command");
        }
        "Update Extension" | "Reinstall Extension" => {
            let title = extension_title(s, &folder);
            update_extension(s, &folder, &title);
        }
        "Uninstall Extension…" => remove_extension(s, &folder),
        _ => {
            if show_extension(s, &folder) {
                s.hide = true;
            }
        }
    }
}

/// The settings window sends "action<tab>id".
pub(crate) fn manage_event(s: &mut State, text: &str) {
    let [action, id] = *text.split('\t').collect::<Vec<_>>() else {
        return;
    };
    match action {
        "enable" | "disable" => set_extension(s, id, action == "enable"),
        "configure" => {
            configure_extension(s, id);
            show_panel(s);
        }
        "reveal" => {
            show_extension(s, id);
        }
        "uninstall" => remove_extension(s, id),
        _ => {}
    }
}

pub(crate) fn set_extension(s: &mut State, id: &str, on: bool) {
    s.settings.disabled.retain(|item| item != id);
    if !on {
        s.settings.disabled.push(id.to_owned());
    } else if let Some((folder, _)) = id.split_once('/') {
        s.settings.disabled.retain(|item| item != folder);
    }
    s.save = true;
    let rows = std::mem::take(&mut s.installed);
    adopt(s, rows);
    if s.page != Page::Home && s.page != Page::Extensions {
        return;
    }
    let selected = s.selected;
    refresh(s);
    if selected < s.rows.len() as u64 {
        s.selected = selected;
    }
    s.changed = true;
}

pub(crate) fn configure_command(s: &mut State, id: &str, title: &str) {
    navigate(s, Page::Plugin);
    s.plugin = title.to_owned();
    s.command = id.to_owned();
    s.plugin_loading = true;
    s.status = "Loading preferences…".to_owned();
    s.outbox.push(format!(
        r#"{{"op":"run","id":{},"configure":true,"light":{}}}"#,
        encode(id),
        s.settings.light
    ));
}

pub(crate) fn configure_extension(s: &mut State, folder: &str) {
    let first = s
        .installed
        .iter()
        .find(|row| folder_of(&row.id) == folder)
        .map(|row| (row.id.clone(), row.keywords.clone()));
    if let Some((id, title)) = first {
        configure_command(s, &id, &title);
    }
}

pub(crate) fn show_extension(s: &mut State, folder: &str) -> bool {
    let path = path_in(&s.data, &format!("extensions/{folder}"));
    let shown = open_path(&path, false, true);
    if !shown {
        toast(s, Tone::Failure, "Couldn’t open the extension’s folder");
    }
    shown
}

pub(crate) fn remove_extension(s: &mut State, folder: &str) {
    if s.store_busy {
        return;
    }
    let title = format!("Uninstall {}?", extension_title(s, folder));
    let path = path_in(&s.data, &format!("extensions/{folder}"));
    let stored = [".bloodcast-release", ".bloodcast-install"]
        .iter()
        .any(|marker| fs::symlink_metadata(path_in(&path, marker)).is_ok());
    let (message, verb) = if stored {
        (
            "Its commands will be removed from Cuebar. Its settings and storage are kept.",
            "Uninstall",
        )
    } else {
        (
            "This extension isn’t from the Store, so its folder moves to the Trash. Its settings and storage are kept.",
            "Move to Trash",
        )
    };
    if native::confirm(title.as_bytes(), message.as_bytes(), verb.as_bytes(), 1) == 0 {
        return;
    }
    s.store_busy = true;
    s.outbox
        .push(format!(r#"{{"op":"remove","id":{}}}"#, encode(folder)));
}

/// Installing an extension again should start fresh, not disabled or in the menu bar.
pub(crate) fn forget_extension(s: &mut State, folder: &str) {
    s.settings.disabled.retain(|id| folder_of(id) != folder);
    s.settings.background.retain(|id| folder_of(id) != folder);
    s.schedule_at = 0;
    s.save = true;
}
