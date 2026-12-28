use std::error::Error;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, Ordering};
use std::{env, fs, process};

use crate::app::actions::actions;
use crate::app::jobs::write_atomic;
use crate::app::navigation::{back, navigate, refresh};
use crate::app::preferences::update_preference;
use crate::app::state::{Page, State};
use crate::extensions::protocol::receive;
use crate::features::saved::clipboard::{clip_received, clip_type};
use crate::features::saved::notes::{note_path, read_notes, save_note};
use crate::search::catalog::{Kind, Row, Settings};

/// A folder of its own for each test, removed afterwards.
struct TempDir(PathBuf);

impl TempDir {
    fn new() -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let name = format!(
            "bloodcast-library-{}-{}",
            process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        );
        let path = env::temp_dir().join(name);
        fs::create_dir(&path).expect("the test folder is new");
        Self(path)
    }

    fn state(&self) -> State {
        let root = self.0.to_str().expect("the test folder is UTF-8");
        State {
            home: root.into(),
            data: root.into(),
            assets: ".".into(),
            ..State::default()
        }
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn local_state() -> State {
    State {
        home: ".".into(),
        data: ".".into(),
        assets: ".".into(),
        ..State::default()
    }
}

#[test]
fn existing_preferences_survive_the_onboarding_upgrade() -> Result<(), Box<dyn Error>> {
    let prefs: Settings = serde_json::from_str(
        r#"{"favorites":["files"],"recent":[],"glass":false,"light":true,"history":true}"#,
    )?;
    assert!(prefs.history && prefs.light && !prefs.glass && !prefs.onboarded);
    assert_eq!(prefs.favorites, ["files"]);
    assert!(prefs.pinned_notes.is_empty());
    Ok(())
}

#[test]
fn notes_survive_restart_and_search_their_body_without_overwriting_concurrent_edits()
-> Result<(), Box<dyn Error>> {
    let dir = TempDir::new();
    let mut s = dir.state();
    save_note(&mut s, "# Launch\n\nVindmølle")?;
    let id = s.editing.clone();
    let mut restored = State {
        page: Page::Notes,
        ..dir.state()
    };
    read_notes(&mut restored);
    restored.query = "vindmølle".into();
    refresh(&mut restored);
    assert_eq!(restored.rows[0].title, "Launch");
    restored.editing = id.clone();
    restored.original = restored.rows[0].preview.clone();
    write_atomic(&note_path(&restored, &id), b"Other editor")?;
    save_note(&mut restored, "My version")?;
    assert_eq!(restored.notes.len(), 2);
    assert_ne!(restored.editing, id);
    assert_eq!(
        fs::read_to_string(note_path(&restored, &id))?,
        "Other editor"
    );
    assert_eq!(
        restored.rows[restored.selected as usize].title,
        "My version"
    );
    Ok(())
}

#[test]
fn history_respects_opt_in_deduplicates_text_and_clears_pins_on_opt_out() {
    let mut s = local_state();
    clip_received(&mut s, "ignored");
    assert!(s.clips.is_empty());
    update_preference(&mut s, 17, true);
    for n in 0..60 {
        clip_received(&mut s, &format!("entry {n}"));
    }
    clip_received(&mut s, "entry 58");
    assert_eq!(s.clips.len(), 50);
    assert_eq!(s.clips[0], "entry 58");
    s.pinned_clips.push("https://example.com".into());
    navigate(&mut s, Page::Clipboard);
    s.filter = 2;
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].group, "Pinned");
    assert_eq!(clip_type("#F3C"), "Colors");
    assert_eq!(clip_type("#xyz"), "Text");
    assert_eq!(clip_type("hi@example.com"), "Emails");
    update_preference(&mut s, 17, false);
    assert!(s.last_clip.is_empty() && s.clips.is_empty() && s.pinned_clips.is_empty());
}

#[test]
fn store_search_includes_commands_installation_state_and_managed_removal() {
    let mut s = State {
        page: Page::Store,
        store_busy: true,
        ..local_state()
    };
    receive(
        &mut s,
        r#"{"topic":"store","items":[{"id":"test","title":"Tools","commands":["Find Special"],"installed":true,"managed":true}]}"#,
    );
    assert!(!s.store_busy && s.listing);
    receive(
        &mut s,
        r#"{"items":[{"id":"test/find","title":"Find Special"}]}"#,
    );
    s.query = "special".into();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert!(
        actions(&s)
            .iter()
            .any(|label| label == "Uninstall Extension…")
    );
    s.product = "test".into();
    navigate(&mut s, Page::Product);
    assert_eq!(s.rows[0].kind, Kind::Extension);
    assert_eq!(s.rows[0].id, "test/find");
    back(&mut s);
    s.filter = 2;
    refresh(&mut s);
    assert!(s.rows.is_empty());
}

#[test]
fn notes_and_clipboard_search_use_preview_text_and_release_notes_on_exit() {
    let mut s = State {
        settings: Settings {
            history: true,
            ..Settings::default()
        },
        ..local_state()
    };
    s.notes = vec![
        Row {
            id: "1".into(),
            title: "First".into(),
            preview: "A Sønderborg story".into(),
            kind: Kind::Note,
            group: "Pinned".into(),
            ..Row::default()
        },
        Row {
            id: "2".into(),
            title: "Sønderborg".into(),
            preview: "Second".into(),
            kind: Kind::Note,
            group: "Notes".into(),
            ..Row::default()
        },
    ];
    navigate(&mut s, Page::Notes);
    s.query = "sønderborg".into();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 3);
    assert_eq!(s.rows[0].id, "2");
    assert_eq!(s.rows[1].id, "1");
    s.filter = 1;
    refresh(&mut s);
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[0].id, "1");
    navigate(&mut s, Page::Home);
    assert!(s.notes.is_empty());
    let clip = "A very long clipboard entry that continues well past the end of the compact title shown in the list. Sønderborg";
    clip_received(&mut s, clip);
    navigate(&mut s, Page::Clipboard);
    s.query = "sønderborg".into();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].preview, clip);
    assert!(s.rows[0].keywords.is_empty());
}
