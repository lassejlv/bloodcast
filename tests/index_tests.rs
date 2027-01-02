use crate::app::actions::actions;
use crate::app::bindings::Binding;
use crate::app::jobs::{Job, finish_job, request_job};
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::features::desktop::system::forget_app;
use crate::files_tests::TempFolder;
use crate::search::applications::{InstalledApp, append_apps, scan};
use crate::search::catalog::{Kind, Row};
use crate::search::index::{same_apps, update_apps};

fn launcher() -> State {
    State {
        home: ".".into(),
        assets: ".".into(),
        data: ".".into(),
        ..State::default()
    }
}

fn row(id: &str, title: &str, kind: Kind) -> Row {
    Row {
        id: id.into(),
        title: title.into(),
        kind,
        ..Row::default()
    }
}

fn app(id: &str, title: &str) -> InstalledApp {
    InstalledApp {
        id: id.into(),
        title: title.into(),
        ..InstalledApp::default()
    }
}

#[test]
fn background_app_changes_preserve_commands_extensions_search_and_selection() {
    let mut s = State {
        query: "editor".into(),
        catalog: vec![
            row("create", "Create Note", Kind::Command),
            row("old", "Editor Old", Kind::App),
            row("keep", "Editor Z", Kind::App),
            row("ext", "Extension", Kind::Extension),
            row("snippet", "Snippet", Kind::Snippet),
        ],
        filter: 1,
        ..launcher()
    };
    refresh(&mut s);
    s.selected = 1;
    let apps = [app("keep", "Editor Z"), app("new", "Editor ZZ")];
    update_apps(&mut s, &apps);
    assert_eq!(s.query, "editor");
    assert_eq!(s.filter, 1);
    assert!(s.changed);
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.selected, 0);
    assert_eq!(s.rows[0].id, "keep");
    assert_eq!(s.catalog.len(), 5);
    assert_eq!(s.catalog[0].id, "create");
    assert_eq!(s.catalog[3].id, "ext");
    assert_eq!(s.catalog[4].id, "snippet");
    s.changed = false;
    update_apps(&mut s, &apps);
    assert!(!s.changed);
    update_apps(&mut s, &[]);
    assert!(s.rows.is_empty());
    assert_eq!(s.selected, 0);
    assert_eq!(s.catalog.len(), 3);
}

#[test]
fn indexing_does_not_navigate_away_or_lose_shortcuts_when_an_app_returns() {
    let mut s = State {
        page: Page::Plugin,
        query: "active".into(),
        rows: vec![row("result", "Active view", Kind::Result)],
        ..launcher()
    };
    s.settings.bindings.push(Binding {
        id: "path".into(),
        alias: "tool".into(),
        slot: 1,
        hotkey: "Ctrl+J".into(),
        ..Binding::default()
    });
    update_apps(&mut s, &[app("path", "Tool")]);
    assert!(!s.changed);
    assert_eq!(s.page, Page::Plugin);
    assert_eq!(s.rows[0].id, "result");
    assert_eq!(s.query, "active");
    assert!(s.outbox.is_empty());
    assert_eq!(s.app_key_changes.len(), 1);
    assert_eq!(s.app_key_changes[0].hotkey, "Ctrl+J");
    s.app_key_changes.clear();
    update_apps(&mut s, &[]);
    assert_eq!(s.app_key_changes.len(), 1);
    assert!(s.app_key_changes[0].hotkey.is_empty());
    assert_eq!(s.settings.bindings[0].alias, "tool");
    assert_eq!(s.settings.bindings[0].hotkey, "Ctrl+J");
}

#[test]
fn index_responses_are_independent_of_helper_jobs_and_cannot_undo_a_manual_refresh() {
    let mut s = State {
        query: "uniqueapp".into(),
        app_revision: 2,
        ..launcher()
    };
    refresh(&mut s);
    assert_eq!(s.rows[0].kind, Kind::Fallback);
    let index = |seq| Job {
        kind: "index".into(),
        seq,
        ..Job::default()
    };
    let job = index(2);
    request_job(
        &mut s,
        Job {
            kind: "ocr".into(),
            ..Job::default()
        },
    );
    request_job(&mut s, job.clone());
    assert_eq!(s.jobs.len(), 2);
    let data = serde_json::to_string(&[app("test", "UniqueApp")]).expect("apps encode");
    finish_job(&mut s, &index(1), 0, &data);
    finish_job(&mut s, &job, 1, &data);
    finish_job(&mut s, &job, 0, "malformed");
    assert!(s.catalog.is_empty());
    assert!(!s.changed);
    finish_job(&mut s, &job, 0, &data);
    let selected = &s.rows[s.selected as usize];
    assert_eq!(selected.kind, Kind::App);
    assert_eq!(selected.id, "test");
    assert_eq!(s.rows[0].title, "UniqueApp");
    assert_eq!(s.query, "uniqueapp");
    navigate(&mut s, Page::Bindings);
    let renamed = serde_json::to_string(&[app("test", "Renamed")]).expect("apps encode");
    finish_job(&mut s, &job, 0, &renamed);
    assert_eq!(s.rows[0].title, "Renamed");
}

#[test]
fn the_app_worker_scans_nested_app_bundles_start_menu_links_and_desktop_entries() {
    let folder = TempFolder::new();
    folder.folder("Tools/Color.app/Contents");
    folder.folder(".Hidden.app");
    folder.folder("Cuebar.app");
    folder.folder("Bloodcast.app");
    folder.file("Tools/Terminal.lnk", "");
    folder.file(
        "music.desktop",
        "[Desktop Entry]\nType=Application\nName=Music\nIcon=player\nKeywords=audio;",
    );
    let mut apps = Vec::new();
    scan(&mut apps, folder.path(), ".app", 1, true);
    assert_eq!(apps.len(), 1);
    assert_eq!(apps[0].title, "Color");
    assert!(apps[0].removable);
    scan(&mut apps, folder.path(), ".lnk", 4, false);
    assert_eq!(apps.len(), 2);
    assert_eq!(apps[1].title, "Terminal");
    assert!(!apps[1].removable);
    scan(&mut apps, folder.path(), ".desktop", 0, false);
    assert_eq!(apps.len(), 3);
    assert_eq!(apps[2].icon, "player");
    assert_eq!(apps[2].keywords, "audio;");
    let encoded = serde_json::to_string(&apps).expect("apps encode");
    let restored: Vec<InstalledApp> = serde_json::from_str(&encoded).expect("apps decode");
    let mut catalog = Vec::new();
    append_apps(&mut catalog, &restored);
    assert!(same_apps(&catalog, &apps));
    assert!(catalog[0].removable);
    apps[2].keywords = "songs;".into();
    assert!(!same_apps(&catalog, &apps));
    apps[2].keywords = "audio;".into();
    apps[0].removable = false;
    assert!(!same_apps(&catalog, &apps));
}

#[test]
fn only_removable_apps_offer_uninstall_and_an_uninstalled_app_leaves_search_right_away() {
    let mut s = State {
        query: "tool".into(),
        catalog: vec![
            Row {
                removable: true,
                ..row("/Applications/Tool.app", "Tool", Kind::App)
            },
            row("/System/Applications/Tool Kit.app", "Tool Kit", Kind::App),
        ],
        ..launcher()
    };
    s.settings.favorites.push("/Applications/Tool.app".into());
    refresh(&mut s);
    let mut apps = 0;
    for i in 0..s.rows.len() {
        if s.rows[i].kind != Kind::App {
            continue;
        }
        s.selected = i as u64;
        let offered = actions(&s)
            .iter()
            .any(|label| label == "Uninstall Application…");
        assert_eq!(offered, s.rows[i].removable, "app {}", s.rows[i].title);
        apps += 1;
    }
    assert_eq!(apps, 2);
    forget_app(&mut s, "/Applications/Tool.app");
    assert_eq!(s.catalog.len(), 1);
    assert!(!s.rows.iter().any(|row| row.title == "Tool"));
    assert!(s.rows.iter().any(|row| row.title == "Tool Kit"));
    assert!(s.settings.favorites.is_empty());
    assert!(s.save);
}
