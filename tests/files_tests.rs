use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};
use std::{env, fs, process};

use crate::app::actions::actions;
use crate::app::navigation::{back, navigate, refresh};
use crate::app::state::{Page, State};
use crate::app::view::loading_results;
use crate::features::switcher::target_rows;
use crate::search::catalog::{Kind, Row};
use crate::search::files::{
    FileHit, FolderVisit, Matches, SearchRequest, finish_search, schedule_search, walk_files,
};

/// A folder of its own for one test, removed when the test ends.
pub(crate) struct TempFolder {
    path: PathBuf,
}

impl TempFolder {
    pub(crate) fn new() -> Self {
        static COUNT: AtomicU64 = AtomicU64::new(0);
        let count = COUNT.fetch_add(1, Ordering::Relaxed);
        let path = env::temp_dir().join(format!("bloodcast-search-{}-{count}", process::id()));
        fs::create_dir_all(&path).expect("the temporary folder is writable");
        Self { path }
    }

    pub(crate) fn path(&self) -> &str {
        self.path.to_str().expect("the temporary folder is UTF-8")
    }

    pub(crate) fn folder(&self, name: &str) {
        fs::create_dir_all(self.path.join(name)).expect("the temporary folder is writable");
    }

    pub(crate) fn file(&self, name: &str, text: &str) {
        fs::write(self.path.join(name), text).expect("the temporary folder is writable");
    }
}

impl Drop for TempFolder {
    fn drop(&mut self) {
        // A leftover folder is the system's to clean and no reason to fail a test.
        let _ = fs::remove_dir_all(&self.path);
    }
}

fn files_page() -> State {
    State {
        home: ".".into(),
        data: ".".into(),
        assets: ".".into(),
        page: Page::Files,
        ..State::default()
    }
}

fn file(id: &str, title: &str) -> Row {
    Row {
        id: id.into(),
        title: title.into(),
        kind: Kind::File,
        ..Row::default()
    }
}

fn hit(path: &str, folder: bool, score: u64) -> FileHit {
    FileHit {
        path: path.into(),
        folder,
        score,
    }
}

#[test]
fn file_search_finds_nested_matches_but_skips_hidden_and_generated_directories() {
    let home = TempFolder::new();
    for folder in [
        "work/project",
        "work/node_modules",
        ".private",
        "Library/Caches",
        "work/Paint.app",
    ] {
        home.folder(folder);
        home.file(&format!("{folder}/årsrapport.pdf"), "fixture");
    }
    home.folder("work/Årsrapport");
    home.file("work/project/old-årsrapport.pdf", "fixture");
    let mut request = SearchRequest {
        dir: home.path().into(),
        query: "årsrapport".into(),
        filter: 0,
    };
    let all = walk_files(&request);
    assert!(!all.partial);
    assert_eq!(all.hits.len(), 3);
    assert!(all.hits[0].folder);
    assert_eq!(all.hits[0].path, format!("{}/work/Årsrapport", home.path()));
    request.filter = 1;
    let files = walk_files(&request);
    assert_eq!(files.hits.len(), 2);
    assert_eq!(
        files.hits[0].path,
        format!("{}/work/project/årsrapport.pdf", home.path())
    );
    request.filter = 2;
    assert_eq!(walk_files(&request).hits.len(), 1);
}

#[test]
fn folder_search_keeps_the_immediate_match_once_and_presents_nested_locations() {
    let mut s = State {
        home: "/me".into(),
        dir: "/me".into(),
        query: "invoice".into(),
        files: vec![file("/me/invoice", "invoice")],
        ..files_page()
    };
    let matches = Matches {
        hits: vec![
            hit("/me/invoice", false, 1000),
            hit("/me/work/invoice.pdf", false, 800),
        ],
        partial: false,
    };
    finish_search(&mut s, &matches);
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[0].group, "This Folder");
    assert_eq!(s.rows[1].subtitle, "work");
    assert_eq!(s.rows[1].group, "In Subfolders");
    back(&mut s);
    assert!(s.found.is_empty());
    assert!(s.query.is_empty());
    assert_eq!(s.rows.len(), 1);
}

#[test]
fn returning_from_a_nested_folder_restores_the_matching_row_and_query() {
    let mut s = State {
        home: "/me".into(),
        dir: "/me/A/Docs".into(),
        ..files_page()
    };
    s.visits.push(FolderVisit {
        dir: "/me".into(),
        query: "docs".into(),
        filter: 2,
        selected: s.dir.clone(),
    });
    back(&mut s);
    assert_eq!(s.dir, "/me");
    assert_eq!(s.query, "docs");
    assert_eq!(s.filter, 2);
    let matches = Matches {
        hits: vec![hit("/me/B/Docs", true, 1000), hit("/me/A/Docs", true, 1000)],
        partial: false,
    };
    finish_search(&mut s, &matches);
    assert_eq!(s.selected, 1);
    navigate(&mut s, Page::Home);
    assert!(s.found.is_empty());
    assert!(s.visits.is_empty());
    assert_eq!(s.file_due, 0);
}

#[test]
fn switcher_keeps_native_identities_across_ranking_filters_and_duplicate_apps() {
    let mut s = State {
        page: Page::Switcher,
        targets: target_rows(
            "Report\tEditor\tedit\tWindow\nMail\t\t\tApplication\nÅben\tEditor\tedit\tMinimized\n",
        ),
        query: "åben".into(),
        ..files_page()
    };
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].target_index, 2);
    s.query.clear();
    s.filter = 1;
    refresh(&mut s);
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[0].title, "Editor");
    assert_eq!(s.rows[1].title, "Mail");
    assert_eq!(s.rows[0].target_index, 0);
    assert_eq!(actions(&s)[0], "Switch To");
    s.filter = 2;
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].target_index, 2);
    navigate(&mut s, Page::Home);
    assert!(s.targets.is_empty());
}

#[test]
fn large_folders_keep_the_best_200_matches_and_respect_file_filters() {
    let mut s = State {
        query: "report".into(),
        ..files_page()
    };
    for i in 0..250 {
        let title = format!("Annual Report {i}.pdf");
        s.files.push(file(&format!("file-{i}"), &title));
    }
    s.files.push(Row {
        id: "folder".into(),
        title: "Report".into(),
        kind: Kind::Folder,
        ..Row::default()
    });
    refresh(&mut s);
    assert_eq!(s.rows.len(), 200);
    assert_eq!(s.rows[0].id, "folder");
    assert_eq!(s.rows[1].priority, 700);
    assert_eq!(s.rows[1].group, "This Folder");
    s.filter = 1;
    refresh(&mut s);
    assert_eq!(s.rows.len(), 200);
    assert!(s.rows.iter().all(|row| row.kind == Kind::File));
    s.filter = 2;
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].id, "folder");
}

#[test]
fn typing_shows_current_files_immediately_and_supersedes_pending_subfolder_searches() {
    let mut s = State {
        query: "re".into(),
        files: vec![file("report", "Report")],
        ..files_page()
    };
    schedule_search(&mut s);
    assert!(s.file_due > 0);
    assert_eq!(s.rows.len(), 1);
    assert!(!loading_results(&s));
    let revision = s.file_revision;
    s.query = "r".into();
    schedule_search(&mut s);
    assert!(s.file_revision > revision);
    assert_eq!(s.file_due, 0);
    assert_eq!(s.rows.len(), 1);
}
