use crate::app::bindings::Binding;
use crate::app::navigation::refresh;
use crate::app::state::State;
use crate::search::applications::desktop_entry;
use crate::search::catalog::{Kind, Row, Settings, builtins};
use crate::search::matching::{Matcher, Typos};
use crate::search::ranking::{rank, remember};

#[test]
fn favorites_lead_suggestions_but_not_exact_matches() {
    let catalog = builtins();
    let settings = Settings {
        favorites: vec!["clipboard".into()],
        ..Settings::default()
    };
    assert_eq!(rank(&catalog, "", &settings, true)[0].id, "clipboard");
    assert_eq!(
        rank(&catalog, "Calculator", &settings, true)[0].id,
        "calculator"
    );
    assert_eq!(rank(&catalog, "clph", &settings, true)[0].id, "clipboard");
    assert!(Matcher::new("sø").find("Sønderborg", Typos::Few).is_some());
}

#[test]
fn desktop_actions_cannot_overwrite_the_main_app_name() {
    let text =
        "[Desktop Entry]\nType=Application\nName=Editor\nIcon=edit\n[Desktop Action New]\nName=New";
    let entry = desktop_entry("a", text).expect("the entry is an application");
    assert_eq!(entry.title, "Editor");
    let hidden = "[Desktop Entry]\nNoDisplay=true\nName=Hide\nType=Application";
    assert!(desktop_entry("a", hidden).is_none());
}

#[test]
fn recent_items_deduplicate_and_evict_the_oldest() {
    let mut ids = vec!["a".to_owned(), "b".to_owned()];
    remember(&mut ids, "b", 2);
    assert_eq!(ids, ["b", "a"]);
    remember(&mut ids, "c", 2);
    assert_eq!(ids, ["c", "b"]);
}

#[test]
fn home_search_adds_one_answer_or_url_and_keeps_fallbacks_last() {
    let mut s = State {
        home: ".".into(),
        data: ".".into(),
        assets: ".".into(),
        catalog: builtins(),
        query: "10+2".into(),
        ..State::default()
    };
    refresh(&mut s);
    assert_eq!(s.rows.len(), 4);
    assert_eq!(s.rows[0].title, "12");
    assert_eq!(s.rows[0].kind, Kind::Copy);
    assert_eq!(s.rows[1].id, "ask");
    assert_eq!(s.rows[2].icon, "globe");
    assert_eq!(s.rows[3].id, "files");
    s.query = " HTTPS://Example.com/Path ".into();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 4);
    assert_eq!(s.rows[0].id, "HTTPS://Example.com/Path");
    assert_eq!(s.rows[0].kind, Kind::Web);
    s.filter = 2;
    refresh(&mut s);
    assert!(s.rows.is_empty());
}

#[test]
fn ranking_preserves_word_boundaries_aliases_and_hotkey_labels() {
    let score = |title| {
        let found = Matcher::new("beta").find(title, Typos::Few);
        found.expect("the title has the word").score
    };
    assert!(score("Beta") > score("Beta Alpha"));
    assert!(score("Beta Alpha") > score("Alpha Beta"));
    assert!(score("Alpha Beta") > score("AlphaBeta"));
    assert!(score("AlphaBeta") > score("Alphabeta"));
    let entries = [
        Row {
            id: "editor".into(),
            title: "Editor".into(),
            subtitle: "Text".into(),
            ..Row::default()
        },
        Row {
            id: "edit".into(),
            title: "Edit".into(),
            ..Row::default()
        },
    ];
    let settings = Settings {
        bindings: vec![
            Binding {
                id: "editor".into(),
                alias: "edit".into(),
                hotkey: "Ctrl+E".into(),
                ..Binding::default()
            },
            Binding {
                id: "editor".into(),
                alias: "other".into(),
                ..Binding::default()
            },
        ],
        ..Settings::default()
    };
    let rows = rank(&entries, "EDIT", &settings, true);
    assert_eq!(rows[0].id, "editor");
    assert_eq!(rows[0].subtitle, "edit · Text");
    assert_eq!(rows[0].info, "Ctrl+E");
    assert_eq!(rank(&entries, "edit", &settings, false)[0].id, "edit");
}
