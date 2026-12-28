use crate::app::bindings::Binding;
use crate::files_tests::TempFolder;
use crate::search::catalog::{Kind, Row, Settings};
use crate::search::files::{SearchRequest, walk_files};
use crate::search::matching::{Matcher, Typos};
use crate::search::ranking::{lower, rank, rank_previews};

fn titled(titles: &[&str]) -> Vec<Row> {
    let row = |title: &&str| Row {
        id: title.to_string(),
        title: title.to_string(),
        ..Row::default()
    };
    titles.iter().map(row).collect()
}

fn ids(rows: &[Row]) -> Vec<&str> {
    rows.iter().map(|row| row.id.as_str()).collect()
}

fn found(titles: &[&str], query: &str) -> Vec<String> {
    let rows = rank(&titled(titles), query, &Settings::default(), true);
    rows.into_iter().map(|row| row.id).collect()
}

const APPS: [&str; 6] = [
    "Calculator",
    "Visual Studio Code",
    "Google Chrome",
    "Final Cut Pro",
    "System Settings",
    "Safari",
];

#[test]
fn typos_swapped_words_and_initials_find_the_title() {
    for (query, title) in [
        ("calcualtor", "Calculator"),
        ("xalculator", "Calculator"),
        ("setings", "System Settings"),
        ("code visual", "Visual Studio Code"),
        ("vsc", "Visual Studio Code"),
        ("gc", "Google Chrome"),
        ("fcp", "Final Cut Pro"),
    ] {
        assert_eq!(found(&APPS, query).first().unwrap(), title, "{query}");
    }
    assert!(found(&APPS, "xyzzy").is_empty());
    assert!(found(&APPS, "calculator photo").is_empty());
}

#[test]
fn a_title_with_the_words_as_typed_comes_first() {
    let titles = ["Center", "Top Left Quarter", "Left Third", "Center Third"];
    assert_eq!(found(&titles, "left t")[0], "Left Third");
    assert_eq!(found(&titles, "center t")[0], "Center Third");
}

#[test]
fn danish_letters_match_in_either_case_and_rank_like_any_other() {
    let names = ["old-årsrapport.pdf", "Årsrapport", "Øl.txt", "ÆRØ.md"];
    assert_eq!(
        found(&names, "årsrapport"),
        ["Årsrapport", "old-årsrapport.pdf"]
    );
    assert_eq!(
        found(&names, "ÅRSRAPPORT"),
        ["Årsrapport", "old-årsrapport.pdf"]
    );
    assert_eq!(found(&names, "øl"), ["Øl.txt"]);
    assert_eq!(found(&names, "ærø"), ["broken on purpose"]);
    assert_eq!(found(&["ΣΑΣΑΣ"], "σασας".trim_end_matches('ς')), ["ΣΑΣΑΣ"]);
}

#[test]
fn what_looks_like_a_filter_is_plain_text() {
    let names = [
        "in:progress.md",
        "ext:todo",
        "a*b.txt",
        "size:big",
        "!new",
        "'quoted'",
        "^top",
        "cost$",
        "src/main",
        "c++ notes",
    ];
    for name in names {
        assert_eq!(found(&names, name).first().unwrap(), name);
    }
    // Not everything but the report.
    assert_eq!(found(&["Report", "Photo"], "!report"), ["Report"]);
}

#[test]
fn letters_in_order_are_always_enough() {
    let titles = [
        "Clipboard History",
        "Årsrapport 2025 (final).pdf",
        ".gitignore",
        "a very long name with a great many words before it gets to the end of the last one.txt",
        "HTTPServer_v2-old.tar.gz",
    ];
    for title in titles {
        let letters: Vec<char> = lower(title).chars().collect();
        for step in 1..5 {
            for start in 0..step {
                let query: String = letters.iter().skip(start).step_by(step).collect();
                let matcher = Matcher::new(&query);
                for typos in [Typos::Few, Typos::Many] {
                    let found = matcher.find(title, typos);
                    assert!(found.is_some_and(|m| m.clean), "{query} in {title}");
                }
            }
        }
    }
}

#[test]
fn use_decides_between_equal_matches_and_length_only_after_that() {
    let rows = titled(&["Notes for Work", "Notes", "Notebook", "Notepad"]);
    let mut settings = Settings {
        bindings: vec![Binding {
            id: "Notes for Work".into(),
            uses: 1,
            ..Binding::default()
        }],
        ..Settings::default()
    };
    let ranked = |settings: &Settings, query| ids(&rank(&rows, query, settings, true)).join(", ");
    assert_eq!(
        ranked(&settings, "note"),
        "Notes for Work, Notes, Notebook, Notepad"
    );
    settings.favorites.push("Notepad".into());
    assert_eq!(
        ranked(&settings, "note"),
        "Notepad, Notes for Work, Notes, Notebook"
    );
    // The last two only match with a typo.
    assert_eq!(
        ranked(&settings, "notes"),
        "Notes, Notes for Work, Notepad, Notebook"
    );
}

#[test]
fn the_whole_title_comes_first_whatever_else_is_used() {
    let rows = titled(&["Node.js", "Node Editor", "Node"]);
    let settings = Settings {
        favorites: vec!["Node.js".into()],
        ..Settings::default()
    };
    assert_eq!(
        ids(&rank(&rows, "node", &settings, true)),
        ["Node", "Node.js", "Node Editor"]
    );
}

#[test]
fn a_typed_keyword_beats_a_title_with_a_typo() {
    let mut rows = titled(&["Rebot", "Restart", "Reboot Log"]);
    rows[1].keywords = "reboot".into();
    let settings = Settings::default();
    assert_eq!(
        ids(&rank(&rows, "reboot", &settings, false)),
        ["Reboot Log", "Restart", "Rebot"]
    );
    rows.pop();
    rows[1].keywords.clear();
    assert_eq!(ids(&rank(&rows, "reboot", &settings, false)), ["Rebot"]);

    let mut notes = titled(&["Shopping", "Meeting"]);
    notes[1].preview = "Meeting\nAsk about shipping".into();
    assert_eq!(
        ids(&rank_previews(notes, "shipping")),
        ["Meeting", "Shopping"]
    );
}

#[test]
fn aliases_and_snippet_keywords_beat_every_title() {
    let mut rows = titled(&["Mail", "Signature", "Mailbox"]);
    rows[1].kind = Kind::Snippet;
    rows[1].keywords = "mail".into();
    let settings = Settings {
        bindings: vec![Binding {
            id: "Mailbox".into(),
            alias: "mail".into(),
            ..Binding::default()
        }],
        ..Settings::default()
    };
    assert_eq!(
        ids(&rank(&rows, "mail", &settings, true)),
        ["Mailbox", "Signature", "Mail"]
    );
}

#[test]
fn folder_scans_look_for_typos_only_without_a_good_match() {
    let home = TempFolder::new();
    home.folder("work/old");
    home.file("work/old/main.rs", "");
    home.file("work/Report 2025.pdf", "");
    let names = |query: &str| -> Vec<String> {
        let request = SearchRequest {
            dir: home.path().into(),
            query: query.into(),
            filter: 0,
        };
        let hits = walk_files(&request).hits;
        let name = |path: &str| path.rsplit('/').next().unwrap().to_owned();
        hits.iter().map(|hit| name(&hit.path)).collect()
    };
    assert_eq!(names("mian.rs"), ["main.rs"]);
    assert_eq!(names("teport"), ["Report 2025.pdf"]);
    assert_eq!(names("2025 report"), ["Report 2025.pdf"]);
    home.file("work/Teport.pdf", "");
    assert_eq!(names("teport"), ["Teport.pdf"]);
}
