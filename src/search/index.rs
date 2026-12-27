use crate::app::jobs::Job;
use crate::app::navigation::refresh;
use crate::app::state::{Page, State};
use crate::search::applications::{InstalledApp, append_apps};
use crate::search::catalog::{Kind, Row};

/// Keep the existing catalog usable while a separate process walks the application folders.
pub(crate) fn index_job(s: &State) -> Job {
    let exe = std::env::current_exe()
        .ok()
        .and_then(|path| path.into_os_string().into_string().ok())
        .unwrap_or_default();
    Job {
        kind: "index".into(),
        argv: vec![exe, "--index-apps".into()],
        seq: s.app_revision,
        seconds: 30,
        ..Job::default()
    }
}

pub(crate) fn same_apps(catalog: &[Row], apps: &[InstalledApp]) -> bool {
    catalog
        .iter()
        .filter(|row| row.kind == Kind::App)
        .map(|row| (&row.id, &row.title, &row.icon, &row.keywords, row.removable))
        .eq(apps
            .iter()
            .map(|app| (&app.id, &app.title, &app.icon, &app.keywords, app.removable)))
}

/// Keep saved shortcuts for temporarily absent apps, but release their global hotkeys.
pub(crate) fn changed_app_keys(s: &mut State, catalog: &[Row]) {
    let has_app =
        |rows: &[Row], id: &str| rows.iter().any(|row| row.kind == Kind::App && row.id == id);
    for entry in &s.settings.bindings {
        if entry.slot == 0 || entry.hotkey.is_empty() {
            continue;
        }
        let after = has_app(catalog, &entry.id);
        if has_app(&s.catalog, &entry.id) == after {
            continue;
        }
        let mut change = entry.clone();
        if !after {
            change.hotkey.clear();
        }
        s.app_key_changes.push(change);
    }
}

pub(crate) fn update_apps(s: &mut State, apps: &[InstalledApp]) {
    if same_apps(&s.catalog, apps) {
        return;
    }
    // Preserve the position of applications among commands, extensions and shortcuts.
    let mut catalog = Vec::with_capacity(s.catalog.len() + apps.len());
    let mut inserted = false;
    for row in &s.catalog {
        if row.kind != Kind::App {
            catalog.push(row.clone());
        } else if !inserted {
            append_apps(&mut catalog, apps);
            inserted = true;
        }
    }
    if !inserted {
        append_apps(&mut catalog, apps);
    }
    changed_app_keys(s, &catalog);
    s.catalog = catalog;
    if s.page != Page::Home && s.page != Page::Bindings {
        return;
    }
    // A newly installed app should take the default selection from the fallback actions.
    let selected = s
        .rows
        .get(s.selected as usize)
        .filter(|row| s.selected != 0 || row.kind != Kind::Fallback)
        .map(|row| row.id.clone())
        .unwrap_or_default();
    refresh(s);
    if let Some(at) = s.rows.iter().position(|row| row.id == selected) {
        s.selected = at as u64;
    }
    s.changed = true;
}
