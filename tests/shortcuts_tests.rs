use std::error::Error;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, Ordering};
use std::{env, fs, process};

use crate::app::actions::{actions, can_pin};
use crate::app::jobs::write_atomic;
use crate::app::navigation::{back, navigate, refresh};
use crate::app::preferences::update_preference;
use crate::app::state::{Page, State};
use crate::app::view::meta;
use crate::features::saved::shortcuts::{
    Library, Shortcut, Substitutions, delete_shortcut, expand_shortcut, find_snippet,
    read_shortcuts, save_shortcut, shortcut_action, shortcut_problem, snippet_keys, takes_input,
    valid_quicklink,
};
use crate::search::catalog::{Kind, Row, Settings, builtins};

/// A folder of its own for each test, removed afterwards.
struct TempDir(PathBuf);

impl TempDir {
    fn new() -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let name = format!(
            "bloodcast-shortcuts-{}-{}",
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

    fn file(&self, name: &str) -> String {
        let path = self.0.join(name);
        path.to_str().expect("the test folder is UTF-8").into()
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn shortcut(name: &str, body: &str) -> Shortcut {
    Shortcut {
        name: name.into(),
        body: body.into(),
        ..Shortcut::default()
    }
}

#[test]
fn snippets_substitute_once_and_preserve_line_breaks_unknown_fields_and_literal_input() {
    let item = shortcut(
        "Reply",
        "Hi {argument}\n{date} {time}: {clipboard} {query} {other} {time}",
    );
    let values = Substitutions {
        input: "Å{time}".into(),
        clipboard: "{date}".into(),
        date: "2026-12-26".into(),
        time: "10:20".into(),
        ..Substitutions::default()
    };
    assert_eq!(
        expand_shortcut(&item, false, &values),
        "Hi Å{time}\n2026-12-26 10:20: {date} Å{time} {other} 10:20"
    );
}

#[test]
fn quicklinks_encode_the_entire_search_term_and_keep_the_destination_fixed() {
    let item = shortcut(
        "Lookup",
        "https://example.org/find/{query}?v={argument}&t={time}",
    );
    assert!(valid_quicklink(&item));
    let values = Substitutions {
        input: "ø &/+?".into(),
        time: "10:20".into(),
        ..Substitutions::default()
    };
    assert_eq!(
        expand_shortcut(&item, true, &values),
        "https://example.org/find/%C3%B8%20%26%2F%2B%3F?v=%C3%B8%20%26%2F%2B%3F&t=10%3A20"
    );
    for text in [
        "file:///a",
        "javascript:alert(1)",
        "https:///path",
        "https://{query}.org/",
        "https://u:p@example.org",
        "https://example.org/?q={clipboard}",
        "https://example.org/?access_token=x",
        "https://example.org/\nfoo",
    ] {
        assert!(!valid_quicklink(&shortcut("Invalid", text)), "{text}");
    }
}

#[test]
fn shortcut_search_rename_and_delete_survive_restart_without_storing_prompt_values()
-> Result<(), Box<dyn Error>> {
    let dir = TempDir::new();
    let mut s = State {
        catalog: builtins(),
        capabilities: 16,
        ..dir.state()
    };
    assert_eq!(
        save_shortcut(
            &mut s,
            "Name: Sign off\r\nKeyword: clip\r\nThanks,\r\n{argument}\r\n"
        ),
        ""
    );
    let id = s.rows[s.selected as usize].id.clone();
    assert_eq!(actions(&s)[0], "Paste to Active App");
    s.shortcuts.library = Library::Quicklinks;
    s.shortcuts.editing = String::new();
    assert_eq!(
        save_shortcut(
            &mut s,
            "Name: Lookup\nKeyword: look\nhttps://example.org/?s={query}"
        ),
        ""
    );
    let mut restored = State {
        catalog: builtins(),
        ..dir.state()
    };
    read_shortcuts(&mut restored);
    read_shortcuts(&mut restored);
    restored.query = "CLIP".into();
    refresh(&mut restored);
    assert_eq!(restored.rows[0].id, id);
    assert!(restored.rows[0].preview.is_empty());
    assert_eq!(actions(&restored)[0], "Copy to Clipboard");
    let input = Substitutions {
        input: "Test input".into(),
        ..Substitutions::default()
    };
    assert_eq!(
        expand_shortcut(&restored.shortcuts.snippets[0], false, &input),
        "Thanks,\nTest input\n"
    );
    assert!(!fs::read_to_string(dir.file("snippets.json"))?.contains("Test input"));
    restored.shortcuts.editing = id.clone();
    assert_eq!(
        save_shortcut(&mut restored, "Name: Intro\nKeyword: hello\nHi!"),
        ""
    );
    assert_eq!(restored.rows[restored.selected as usize].id, id);
    assert_eq!(restored.rows[restored.selected as usize].title, "Intro");
    assert_eq!(delete_shortcut(&mut restored, Library::Snippets, &id), "");
    read_shortcuts(&mut s);
    assert!(s.shortcuts.snippets.is_empty());
    assert_eq!(s.shortcuts.quicklinks.len(), 1);
    navigate(&mut s, Page::Quicklinks);
    assert!(actions(&s).iter().any(|label| label == "Copy URL"));
    Ok(())
}

#[test]
fn shortcuts_reject_conflicts_invalid_drafts_and_damaged_files_without_losing_saved_text()
-> Result<(), Box<dyn Error>> {
    let dir = TempDir::new();
    let path = dir.file("snippets.json");
    let mut s = dir.state();
    assert_eq!(
        save_shortcut(&mut s, "Name: One\nKeyword: reply\nFirst"),
        ""
    );
    assert_ne!(
        save_shortcut(&mut s, "Name: Two\nKeyword: REPLY\nSecond"),
        ""
    );
    assert_eq!(save_shortcut(&mut s, "Name: Two\nKeyword: \nSecond"), "");
    assert_eq!(s.shortcuts.snippets.len(), 2);
    assert_ne!(save_shortcut(&mut s, "Name: \nKeyword: \nOops"), "");
    assert_ne!(save_shortcut(&mut s, "Name: Empty\nKeyword: \n"), "");
    assert_ne!(save_shortcut(&mut s, "Not a template"), "");
    s.shortcuts.editing = s.shortcuts.snippets[0].id.clone();
    write_atomic(&path, b"[]")?;
    assert_ne!(
        save_shortcut(&mut s, "Name: Different\nKeyword: \nChanged"),
        ""
    );
    assert_eq!(fs::read_to_string(&path)?, "[]");
    write_atomic(&path, b"damaged")?;
    let id = s.shortcuts.snippets[0].id.clone();
    assert_ne!(delete_shortcut(&mut s, Library::Snippets, &id), "");
    assert_eq!(fs::read_to_string(&path)?, "damaged");
    assert_eq!(s.shortcuts.snippets.len(), 2);
    Ok(())
}

#[test]
fn quicklink_prompts_stay_local_and_keep_the_chosen_action_while_typing() {
    let dir = TempDir::new();
    let mut s = dir.state();
    s.shortcuts.library = Library::Quicklinks;
    assert_eq!(
        save_shortcut(
            &mut s,
            "Name: Lookup\nKeyword: go\nhttps://example.org/?q={query}"
        ),
        ""
    );
    let row = s.rows[s.selected as usize].clone();
    shortcut_action(&mut s, &row, "Copy URL");
    assert!(s.query.is_empty());
    assert_eq!(s.page, Page::Substitute);
    assert_eq!(actions(&s), ["Copy URL"]);
    shortcut_action(&mut s, &row, "Copy URL");
    assert!(!s.notice.is_empty() && !s.hide);
    s.query = "local search input".into();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].id, row.id);
    assert!(s.outbox.is_empty());
    back(&mut s);
    assert!(s.query.is_empty());
}

#[test]
fn snippet_keywords_reach_the_native_watcher_and_expansion_picks_the_right_snippet()
-> Result<(), Box<dyn Error>> {
    let dir = TempDir::new();
    let defaults: Settings = serde_json::from_str("{}")?;
    assert!(defaults.expand_snippets);
    let mut s = dir.state();
    assert_eq!(
        save_shortcut(&mut s, "Name: Address\nKeyword: ;addr\n1 Infinite Loop"),
        ""
    );
    assert_eq!(
        save_shortcut(&mut s, "Name: No keyword\nKeyword: \nplain"),
        ""
    );
    assert_eq!(
        save_shortcut(&mut s, "Name: Greeting\nKeyword: hi\nHello {argument}"),
        ""
    );
    let address = s.shortcuts.snippets[0].id.clone();
    let greeting = s.shortcuts.snippets[2].id.clone();
    assert_eq!(
        snippet_keys(&s),
        format!("{address}\t;addr\n{greeting}\thi")
    );
    update_preference(&mut s, 52, false);
    assert!(!s.settings.expand_snippets && s.snippets_changed && s.save);
    // Expanding pastes into the front app for real, so only its decisions are tested here.
    assert!(find_snippet(&s, "snippet-gone").is_none());
    let found = find_snippet(&s, &greeting).expect("the greeting was saved");
    assert_eq!(found.name, "Greeting");
    assert!(takes_input(&found));
    let plain = find_snippet(&s, &address).expect("the address was saved");
    assert!(!takes_input(&plain));
    Ok(())
}

#[test]
fn custom_ai_commands_save_to_their_own_file_share_keywords_and_run_as_a_new_chat()
-> Result<(), Box<dyn Error>> {
    let dir = TempDir::new();
    let mut s = State {
        catalog: builtins(),
        ..dir.state()
    };
    s.settings.ask_provider = "openai".into();
    assert_eq!(save_shortcut(&mut s, "Name: Snip\nKeyword: tr\nhello"), "");
    s.shortcuts.library = Library::Prompts;
    s.shortcuts.editing = String::new();
    assert_ne!(
        save_shortcut(
            &mut s,
            "Name: Translate\nKeyword: TR\nTranslate to Danish:\n{selection}"
        ),
        ""
    );
    assert_eq!(
        save_shortcut(
            &mut s,
            "Name: Translate\nKeyword: dk\nTranslate to Danish:\n{selection}"
        ),
        ""
    );
    assert_eq!(
        save_shortcut(
            &mut s,
            "Name: Idea\nKeyword: \nGive me one idea for {argument} on {date}"
        ),
        ""
    );
    assert!(fs::read_to_string(dir.file("ai-commands.json"))?.contains("Translate to Danish"));
    assert!(!fs::read_to_string(dir.file("snippets.json"))?.contains("Translate"));
    assert_eq!(s.page, Page::Home);
    assert_eq!(s.rows[s.selected as usize].title, "Idea");
    let mut restored = State {
        catalog: builtins(),
        ..dir.state()
    };
    read_shortcuts(&mut restored);
    assert_eq!(restored.shortcuts.prompts.len(), 2);
    assert_eq!(restored.shortcuts.snippets.len(), 1);
    let rows: Vec<&Row> = restored
        .catalog
        .iter()
        .filter(|row| row.kind == Kind::Prompt)
        .collect();
    assert_eq!(rows.len(), 2);
    assert_eq!(
        rows[0].actions,
        ["Run on Selection", "Edit AI Command", "Delete AI Command…"]
    );
    assert_eq!(rows[1].actions[0], "Ask AI");
    assert_eq!(meta(rows[0]), "AI Command");
    assert!(can_pin(rows[0]));
    let big = shortcut("Big", &"x".repeat(8001));
    assert_ne!(shortcut_problem(&big, Library::Prompts), "");
    // A prompt without {selection} asks for its argument, then opens a chat.
    let idea = s.rows[s.selected as usize].clone();
    shortcut_action(&mut s, &idea, "Ask AI");
    assert_eq!(s.page, Page::Substitute);
    assert_eq!(actions(&s), ["Ask AI"]);
    s.query = "dinner".into();
    refresh(&mut s);
    shortcut_action(&mut s, &idea, "Ask AI");
    assert_eq!(s.page, Page::Ask);
    assert!(s.asking);
    assert_eq!(s.chat_paste, 0);
    assert_eq!(s.outbox.len(), 1);
    assert!(s.outbox[0].contains("Give me one idea for dinner on "));
    assert!(!s.outbox[0].contains("{date}"));
    let selection = Substitutions {
        selection: "x".into(),
        ..Substitutions::default()
    };
    assert_eq!(
        expand_shortcut(&shortcut("n", "a {selection} b"), false, &selection),
        "a x b"
    );
    assert_eq!(
        expand_shortcut(
            &shortcut("n", "https://x.org/{selection}"),
            true,
            &selection
        ),
        "https://x.org/{selection}"
    );
    let id = restored.shortcuts.prompts[0].id.clone();
    assert!(id.starts_with("prompt-"));
    assert_eq!(delete_shortcut(&mut restored, Library::Prompts, &id), "");
    assert_eq!(restored.shortcuts.prompts.len(), 1);
    Ok(())
}

/// Snippets can hold private text, so a new file is for this user only.
#[cfg(unix)]
#[test]
fn saved_shortcuts_are_private_and_keep_permissions_the_user_chose() {
    use std::os::unix::fs::PermissionsExt;

    let dir = TempDir::new();
    let mut s = dir.state();
    s.shortcuts.library = Library::Snippets;
    let path = dir.file("snippets.json");
    let mode = || fs::metadata(&path).unwrap().permissions().mode() & 0o777;
    assert_eq!(save_shortcut(&mut s, "Name: One\nKeyword: \nFirst"), "");
    assert_eq!(mode(), 0o600);
    fs::set_permissions(&path, fs::Permissions::from_mode(0o640)).unwrap();
    s.shortcuts.editing.clear();
    assert_eq!(save_shortcut(&mut s, "Name: Two\nKeyword: \nSecond"), "");
    assert_eq!(mode(), 0o640);
}
