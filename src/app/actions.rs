use crate::app::state::{Page, State};
use crate::extensions::background::stop_label;
use crate::search::catalog::{Kind, Row};

pub(crate) fn action_title(row: &Row) -> String {
    if let Some(first) = row.actions.first() {
        return first.clone();
    }
    let title = match row.kind {
        Kind::App => "Open Application",
        Kind::Target => "Switch To",
        Kind::Snippet | Kind::Quicklink => "Open",
        Kind::Prompt => "Ask AI",
        Kind::File => "Open File",
        Kind::Folder => "Browse Folder",
        Kind::Web => "Open in Browser",
        Kind::Copy | Kind::Emoji | Kind::Fallback | Kind::Clip => "Copy to Clipboard",
        Kind::Extension => "Run Extension",
        Kind::Result => "Back",
        Kind::Note => "Open Note",
        Kind::Product => "Show Details",
        Kind::Command => match row.id.as_str() {
            "binding" => "Save",
            _ if row.window_action != 0 => "Move Window",
            "submit" => "Continue",
            "quit" => "Quit",
            "directory" => "Open Folder",
            "history" => "Enable",
            "create" => "Create Note",
            id if id.starts_with("ai:") => "Run on Selection",
            _ => "Open Command",
        },
    };
    title.to_owned()
}

pub(crate) fn can_pin(r: &Row) -> bool {
    matches!(
        r.kind,
        Kind::App
            | Kind::Command
            | Kind::Extension
            | Kind::Snippet
            | Kind::Quicklink
            | Kind::Prompt
    )
}

pub(crate) fn actions(s: &State) -> Vec<String> {
    let Some(row) = s.rows.get(s.selected as usize) else {
        return Vec::new();
    };
    if s.page == Page::Bindings {
        return vec!["Set Hotkey".to_owned(), "Set Alias".to_owned()];
    }
    let mut labels = if row.actions.is_empty() {
        vec![action_title(row)]
    } else {
        row.actions.clone()
    };
    let complete = matches!(s.page, Page::Ask | Page::Substitute)
        || matches!(
            row.kind,
            Kind::Result | Kind::Note | Kind::Clip | Kind::Product | Kind::Emoji | Kind::Fallback
        )
        || row.actions.iter().any(|label| label == "Enable Command")
        || !row.card.left.is_empty();
    if complete {
        return labels;
    }
    let mut add = |label: &str| labels.push(label.to_owned());
    if can_pin(row) && s.page == Page::Home {
        add(if s.settings.favorites.contains(&row.id) {
            "Remove from Favorites"
        } else {
            "Add to Favorites"
        });
    }
    // Store apps on Windows have no file to show.
    if (row.kind == Kind::App && !row.id.starts_with("shell:"))
        || matches!(row.kind, Kind::Folder | Kind::File)
    {
        add("Show in Folder");
        add("Copy Path");
        if row.kind != Kind::App {
            add("Copy Name");
        }
        if row.kind == Kind::Folder {
            add("Open in File Manager");
        }
    } else if row.kind == Kind::Web {
        add("Copy URL");
    } else if row.kind == Kind::Copy && !row.subtitle.is_empty() {
        add("Copy Expression");
    }
    if can_pin(row)
        && (matches!(s.page, Page::Home | Page::Windows | Page::Bindings)
            || matches!(
                row.kind,
                Kind::Extension | Kind::Snippet | Kind::Quicklink | Kind::Prompt
            ))
    {
        add("Set Alias");
        add("Set Hotkey");
    }
    if row.kind == Kind::Extension {
        add("Configure Extension");
        if s.settings.background.contains(&row.id) {
            add(&stop_label(row));
        }
        add("Disable Command");
        if s.page != Page::Extensions {
            add("Manage Extension");
            add("Uninstall Extension…");
        }
    }
    if row.kind == Kind::App && row.removable {
        add("Uninstall Application…");
    }
    labels
}
