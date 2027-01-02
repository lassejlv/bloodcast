use std::fs;
use std::path::PathBuf;

use crate::app::bindings::{Binding, binding, chord, free_slot, put_binding, record_launch};
use crate::app::navigation::navigate;
use crate::app::preferences::update_preference;
use crate::app::state::{Page, State};
use crate::extensions::discovery::discover;
use crate::extensions::protocol::receive;
use crate::features::desktop::windows::window_rows;
use crate::features::saved::history::{load_vault, media_received, save_vault};
use crate::search::catalog::Row;
use crate::search::ranking::rank;

fn state() -> State {
    State {
        data: ".".to_owned(),
        home: ".".to_owned(),
        assets: ".".to_owned(),
        ..State::default()
    }
}

fn keys(text: &str) -> Option<(u32, u32)> {
    chord(text).map(|(mods, code, _)| (mods, code))
}

/// A folder of its own for one test, removed again when the test ends.
struct Scratch(PathBuf);

impl Scratch {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!("cuebar-{name}-{}", std::process::id()));
        fs::create_dir_all(&path).expect("create scratch folder");
        Self(path)
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn hotkey_parsing_normalizes_modifiers_and_rejects_bare_keys() {
    assert_eq!(keys("Ctrl + Alt + j"), Some((3, 74)));
    assert_eq!(keys("option+shift+7"), Some((6, 55)));
    assert_eq!(chord("Ctrl+Control+D"), None);
    assert_eq!(chord("shift+a"), None);
    assert_eq!(chord("J"), None);
    assert_eq!(chord("Cmd+F13"), None);
    assert_eq!(chord("Space"), None);
    assert_eq!(chord("Shift+Space"), None);
    let command = if cfg!(target_os = "macos") {
        "Cmd"
    } else {
        "Super"
    };
    assert_eq!(
        chord("ctrl + cmd + space"),
        Some((9, 32, format!("Ctrl+{command}+Space")))
    );
    let taken = Binding {
        id: "files".to_owned(),
        slot: 1,
        ..Binding::default()
    };
    assert_eq!(free_slot(&[taken]), 2);
}

#[test]
fn local_usage_breaks_ties_and_exact_aliases_outrank_other_matches() {
    let rows = [("a", "Project A"), ("b", "Project B")].map(|(id, title)| Row {
        id: id.to_owned(),
        title: title.to_owned(),
        ..Row::default()
    });
    let mut s = state();
    record_launch(&mut s, &rows[1]);
    record_launch(&mut s, &rows[1]);
    s.settings.recent.clear();
    assert_eq!(rank(&rows, "proj", &s.settings, true)[0].id, "b");
    let alias = Binding {
        id: "a".to_owned(),
        alias: "pb".to_owned(),
        ..Binding::default()
    };
    put_binding(&mut s.settings, &alias);
    assert_eq!(rank(&rows, "pb", &s.settings, true)[0].id, "a");
    assert_eq!(binding(&s.settings, "b").uses, 2);
    let saved = serde_json::to_string(&s.settings).expect("encode settings");
    assert!(!saved.contains("proj"));
}

#[test]
fn manifest_only_indexing_lists_commands_without_starting_the_bridge() {
    let data = Scratch::new("manifest-index");
    let mut s = State {
        data: data.0.to_str().expect("UTF-8 temp path").to_owned(),
        ..state()
    };
    let path = data.0.join("extensions/sample");
    fs::create_dir_all(path.join("src")).expect("create extension");
    fs::write(
        path.join("package.json"),
        r#"{"title":"Sample","commands":[{"name":"demo","title":"Test Form","mode":"view","arguments":[{"name":"name","type":"text"}]},{"name":"invalid","title":"Missing","mode":"no-view"}]}"#,
    )
    .expect("write manifest");
    fs::write(path.join("src/demo.tsx"), "throw new Error()").expect("write command");
    discover(&mut s);
    assert_eq!(s.catalog.len(), 1);
    assert_eq!(s.catalog[0].id, "sample/demo");
    assert_eq!(s.catalog[0].fields[0].placeholder, "name");
    assert!(s.outbox.is_empty());

    fs::write(path.join("src/invalid.js"), "throw new Error()").expect("install missing command");
    discover(&mut s);
    assert_eq!(s.catalog.len(), 2);
    s.visible = true;
    navigate(&mut s, Page::Plugin);
    s.changed = true;
    s.command = "sample/invalid".to_owned();
    crate::extensions::commands::start_command(&mut s);
    assert!(!crate::app::r#loop::should_render(&s));
}

#[test]
fn large_clipboard_entries_live_outside_search_rows_and_only_opt_in_queues_a_vault_write() {
    let mut s = state();
    update_preference(&mut s, 17, true);
    media_received(&mut s, 4, b"/tmp/a.txt\n/tmp/b.txt");
    media_received(&mut s, 3, b"example");
    media_received(&mut s, 3, b"example");
    navigate(&mut s, Page::Clipboard);
    assert_eq!((s.media.len(), s.rows.len()), (2, 2));
    assert_eq!(s.rows[0].subtitle, "Images");
    assert!(s.rows[0].preview.is_empty());
    assert_eq!(s.rows[1].title, "a.txt");
    save_vault(&mut s);
    assert!(s.outbox.is_empty());
    load_vault(&mut s);
    receive(&mut s, r#"{"topic":"vault-load","error":"locked"}"#);
    save_vault(&mut s);
    assert!(!s.vault_ready && s.outbox.len() == 1);
    load_vault(&mut s);
    receive(&mut s, r#"{"topic":"vault-load"}"#);
    save_vault(&mut s);
    assert_eq!(s.vault_pending, "vault-save");
    assert!(!s.settings.encrypted);
    receive(&mut s, r#"{"topic":"vault-save"}"#);
    assert!(s.settings.encrypted);
    update_preference(&mut s, 17, false);
    assert_eq!(s.vault_pending, "vault-clear");
    assert!(s.media.is_empty() && !s.settings.encrypted);
}

#[test]
fn leaving_an_assistant_query_drops_its_late_reply() {
    let mut s = State {
        page: Page::Ask,
        asking: true,
        ask_id: 1,
        ..state()
    };
    navigate(&mut s, Page::Home);
    receive(&mut s, r#"{"topic":"answer","seq":1,"text":"stale"}"#);
    assert!(s.answer.is_empty());
    assert_eq!(s.page, Page::Home);
}

#[test]
fn macos_hotkeys_accept_punctuation_and_national_letters() {
    if !cfg!(target_os = "macos") {
        for text in ["Ctrl+.", "Ctrl++", "Ctrl+Alt+-", "Ctrl+å"] {
            assert_eq!(chord(text), None);
        }
        return;
    }
    assert_eq!(chord("Ctrl + ."), Some((1, 46, "Ctrl+.".to_owned())));
    assert_eq!(keys("Ctrl+,"), Some((1, 44)));
    assert_eq!(keys("Cmd+Shift+-"), Some((12, 45)));
    assert_eq!(chord("ctrl++"), Some((1, 43, "Ctrl++".to_owned())));
    assert_eq!(
        chord("ctrl+alt+å"),
        Some((3, 0xC5, "Ctrl+Option+Å".to_owned()))
    );
    for text in [".", "Shift+.", "+", "++", "Ctrl+", "Ctrl+.."] {
        assert_eq!(chord(text), None, "{text}");
    }
}

#[test]
fn macos_window_commands_accept_arrow_shortcuts_and_keep_existing_action_ids() {
    if cfg!(target_os = "macos") {
        assert_eq!(keys("Ctrl+Shift+Cmd+Left"), Some((13, 63234)));
        assert_eq!(keys("Ctrl+Shift+Cmd+→"), Some((13, 63235)));
        assert_eq!(keys("Ctrl+Shift+Cmd+Down"), Some((13, 63233)));
        assert_eq!(keys("Ctrl+Shift+Cmd+Up"), Some((13, 63232)));
        assert_eq!(chord("Shift+Left"), None);
        let rows = window_rows();
        assert_eq!(rows[9].title, "Center");
        assert_eq!(rows[9].id, "window:10");
        assert_eq!(rows[16].title, "Center Half");
        assert_eq!(rows[16].window_action, 17);
    } else {
        assert_eq!(chord("Ctrl+Shift+Cmd+Left"), None);
        assert!(!window_rows().iter().any(|row| row.title == "Center Half"));
    }
}
