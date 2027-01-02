use std::collections::HashSet;
use std::{env, fs};

use serde::{Deserialize, Serialize};

use crate::app::native::{self, path_in};
use crate::app::renamed::OWN_TITLES;
use crate::features::ai::chat::ai_command_rows;
use crate::features::desktop::system::system_rows;
use crate::features::desktop::windows::window_rows;
use crate::search::catalog::{Kind, Row, builtins};
use crate::search::folders::list_folder;
use crate::search::ranking::position;

/// Room for a helper's answer.
const HELPER_OUTPUT: usize = 1024 * 1024;

const PREFERRED: [&str; 12] = [
    "Finder",
    "Safari",
    "Google Chrome",
    "Firefox",
    "Ghostty",
    "Terminal",
    "Visual Studio Code",
    "File Manager",
    "Mail",
    "Messages",
    "Notepad",
    "Calculator",
];

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub(crate) struct InstalledApp {
    pub(crate) id: String,
    pub(crate) title: String,
    #[serde(default)]
    pub(crate) icon: String,
    #[serde(default)]
    pub(crate) keywords: String,
    #[serde(default)]
    pub(crate) priority: u64,
    #[serde(default)]
    pub(crate) removable: bool,
}

pub(crate) fn desktop_entry(path: &str, text: &str) -> Option<InstalledApp> {
    let mut entry = InstalledApp {
        id: path.to_owned(),
        ..InstalledApp::default()
    };
    let mut active = false;
    let mut app = false;
    for line in text.lines() {
        if line.starts_with('[') {
            active = line == "[Desktop Entry]";
        }
        if !active {
            continue;
        }
        if line == "Hidden=true" || line == "NoDisplay=true" {
            return None;
        }
        if line == "Type=Application" {
            app = true;
        } else if let Some(title) = line.strip_prefix("Name=") {
            entry.title = title.to_owned();
        } else if let Some(icon) = line.strip_prefix("Icon=") {
            entry.icon = icon.to_owned();
        } else if let Some(keywords) = line.strip_prefix("Keywords=") {
            entry.keywords = keywords.to_owned();
        }
    }
    (app && !entry.title.is_empty()).then_some(entry)
}

/// Symlinked bundles like Safari point into the system cryptex and can't be uninstalled.
pub(crate) fn scan(
    rows: &mut Vec<InstalledApp>,
    dir: &str,
    suffix: &str,
    depth: u64,
    removable: bool,
) {
    let Ok(entries) = list_folder(dir) else {
        return;
    };
    for entry in entries {
        if entry.name.starts_with('.') {
            continue;
        }
        let path = path_in(dir, &entry.name);
        if let Some(title) = without_suffix(&entry.name, suffix) {
            if suffix == ".desktop" {
                if let Ok(text) = fs::read_to_string(&path) {
                    rows.extend(desktop_entry(&path, &text));
                }
            } else if !OWN_TITLES.contains(&title) {
                rows.push(InstalledApp {
                    id: path,
                    title: title.to_owned(),
                    removable: removable && !entry.kind.is_symlink(),
                    ..InstalledApp::default()
                });
            }
        } else if entry.kind.is_dir() && depth > 0 {
            scan(rows, &path, suffix, depth - 1, removable);
        }
    }
}

/// `name` without `suffix`, whatever the case of its letters.
fn without_suffix<'name>(name: &'name str, suffix: &str) -> Option<&'name str> {
    let (stem, tail) = name.split_at_checked(name.len().checked_sub(suffix.len())?)?;
    tail.eq_ignore_ascii_case(suffix).then_some(stem)
}

/// Windows knows which apps can be removed, and lists the ones from the Store, which have no Start menu links.
pub(crate) fn complete_apps(apps: &mut Vec<InstalledApp>) {
    let mut output = vec![0; HELPER_OUTPUT];
    let links: Vec<&str> = apps.iter().map(|app| app.id.as_str()).collect();
    let marks = native::helper(b"removable", links.join("\n").as_bytes(), &mut output);
    if marks & 255 == 0 && (marks >> 8) as usize == apps.len() {
        for (app, &mark) in apps.iter_mut().zip(&output) {
            app.removable = mark == b'1';
        }
    }
    let found = native::helper(b"store-apps", b"", &mut output);
    if found & 255 != 0 {
        return;
    }
    let Some(text) = output.get(..(found >> 8) as usize) else {
        return;
    };
    let extra: Vec<InstalledApp> =
        serde_json::from_str(&String::from_utf8_lossy(text)).unwrap_or_default();
    apps.extend(
        extra
            .into_iter()
            .filter(|app| !OWN_TITLES.contains(&app.title.as_str())),
    );
}

pub(crate) fn installed_apps(home: &str) -> Vec<InstalledApp> {
    let mut apps = Vec::new();
    if cfg!(target_os = "macos") {
        apps.push(InstalledApp {
            id: "/System/Library/CoreServices/Finder.app".into(),
            title: "Finder".into(),
            ..InstalledApp::default()
        });
        for dir in [
            &format!("{home}/Applications"),
            "/Applications",
            "/System/Applications",
            "/System/Library/CoreServices/Applications",
        ] {
            scan(&mut apps, dir, ".app", 1, !dir.starts_with("/System/"));
        }
    } else if cfg!(windows) {
        for key in ["APPDATA", "ProgramData"] {
            if let Ok(base) = env::var(key) {
                let menu = path_in(&base, "Microsoft\\Windows\\Start Menu\\Programs");
                scan(&mut apps, &menu, ".lnk", 4, false);
            }
        }
        complete_apps(&mut apps);
    } else if cfg!(target_os = "linux") {
        for dir in [
            &format!("{home}/.local/share/applications"),
            "/usr/local/share/applications",
            "/usr/share/applications",
            "/var/lib/flatpak/exports/share/applications",
            "/var/lib/snapd/desktop/applications",
        ] {
            scan(&mut apps, dir, ".desktop", 0, false);
        }
    }
    for app in &mut apps {
        app.priority = position(&PREFERRED, &app.title);
    }
    apps.sort_by(|a, b| {
        b.priority
            .cmp(&a.priority)
            .then_with(|| a.title.cmp(&b.title))
    });
    let mut seen = HashSet::new();
    apps.retain(|app| seen.insert(app.title.clone()));
    apps
}

pub(crate) fn append_apps(catalog: &mut Vec<Row>, apps: &[InstalledApp]) {
    catalog.extend(apps.iter().map(|app| Row {
        id: app.id.clone(),
        title: app.title.clone(),
        kind: Kind::App,
        icon: app.icon.clone(),
        keywords: app.keywords.clone(),
        priority: app.priority,
        removable: app.removable,
        ..Row::default()
    }));
}

pub(crate) fn applications(home: &str) -> Vec<Row> {
    let mut result = builtins();
    result.extend(system_rows());
    result.extend(window_rows());
    result.extend(ai_command_rows());
    append_apps(&mut result, &installed_apps(home));
    result
}
