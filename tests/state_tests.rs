use crate::app::actions::actions;
use crate::app::jobs::{Job, finish_job, lane, next_job, request_job, stale};
use crate::app::r#loop::wait_until;
use crate::app::navigation::{back, dismiss, leave, navigate, patience, refresh, step};
use crate::app::preferences::{ai_settings_flags, update_preference};
use crate::app::state::{Page, State};
use crate::app::view::selection_only;
use crate::extensions::commands::submit_field;
use crate::extensions::host::{fetch_runtime, start_bridge};
use crate::extensions::protocol::{receive, request_list};
use crate::extensions::store::open_store;
use crate::search::catalog::{Argument, Choice, Kind, Settings, builtins};

fn state(home: &str) -> State {
    State {
        home: home.to_owned(),
        assets: ".".to_owned(),
        data: ".".to_owned(),
        ..State::default()
    }
}

fn argument(name: &str, placeholder: &str, required: bool) -> Argument {
    Argument {
        name: name.to_owned(),
        placeholder: placeholder.to_owned(),
        required,
        ..Argument::default()
    }
}

fn dropdown(argument: Argument, choices: &[(&str, &str)]) -> Argument {
    Argument {
        kind: "dropdown".to_owned(),
        choices: choices
            .iter()
            .map(|(title, value)| Choice {
                title: (*title).to_owned(),
                value: (*value).to_owned(),
            })
            .collect(),
        ..argument
    }
}

fn job(kind: &str, seq: u64) -> Job {
    Job {
        kind: kind.to_owned(),
        seq,
        ..Job::default()
    }
}

#[test]
fn saved_settings_keep_spotlight_and_show_the_menu_bar_item() -> Result<(), serde_json::Error> {
    // settings saved before these switches existed
    let older: Settings = serde_json::from_str(r#"{"light":true}"#)?;
    assert!(older.menu_bar && !older.replace_spotlight);
    let flags = ai_settings_flags(&State {
        settings: Settings {
            replace_spotlight: true,
            menu_bar: false,
            ..Settings::default()
        },
        ..state("/nonexistent")
    });
    assert_eq!(flags & (1 << 23 | 1 << 24), 1 << 23);
    Ok(())
}

#[test]
fn the_launcher_filters_wraps_and_backs_out_one_level_at_a_time() {
    let mut s = State {
        catalog: builtins(),
        ..state("/me")
    };
    refresh(&mut s);
    step(&mut s, false);
    assert_eq!(s.selected, s.rows.len() as u64 - 1);
    step(&mut s, true);
    assert_eq!(s.selected, 0);
    navigate(&mut s, Page::Calculator);
    s.query = "128 * 1.25".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows[0].id, "160");
    back(&mut s);
    assert_eq!(s.query, "");
    assert_eq!(s.page, Page::Calculator);
    back(&mut s);
    assert_eq!(s.page, Page::Home);
    assert!(!s.hide);
    back(&mut s);
    assert!(s.hide);
}

#[test]
fn extension_responses_replace_rows_without_changing_the_command_index() {
    let mut s = state("/me");
    request_list(&mut s);
    receive(
        &mut s,
        r#"{"items":[{"id":"symbols/search","title":"Search Symbols","mode":"view"}]}"#,
    );
    assert!(!s.listing);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].kind, Kind::Extension);
    navigate(&mut s, Page::Plugin);
    s.plugin = "Search Symbols".to_owned();
    receive(
        &mut s,
        r#"{"items":[{"title":"ø","actions":["Copy","Open"]}],"placeholder":"Filter"}"#,
    );
    assert_eq!(actions(&s), ["Copy", "Open"]);
    assert_eq!(s.placeholder, "Filter");
    receive(&mut s, r#"{"done":true,"message":"Finished"}"#);
    assert_eq!(s.page, Page::Home);
    assert_eq!(s.notice, "Finished");
}

#[test]
fn a_missing_extensions_host_is_not_fatal_to_built_in_search() {
    let mut s = State {
        assets: "/missing".to_owned(),
        catalog: builtins(),
        ..state("/me")
    };
    let host = start_bridge(&mut s, vec!["/missing/Bridge".to_owned()]);
    assert!(host.is_none());
    s.query = "clip".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows[0].id, "clipboard");
}

#[test]
fn text_arguments_are_checked_and_passed_as_data_to_the_worker() {
    let mut s = State {
        page: Page::Arguments,
        command: "demo/find".to_owned(),
        fields: vec![
            argument("term", "Search", true),
            argument("category", "Filter", false),
        ],
        ..state(".")
    };
    refresh(&mut s);
    submit_field(&mut s);
    assert!(s.outbox.is_empty() && s.field == 0);
    s.query = "a\"b".to_owned();
    submit_field(&mut s);
    assert!(s.field == 1 && s.query.is_empty());
    submit_field(&mut s);
    assert_eq!(s.page, Page::Plugin);
    assert_eq!(
        s.outbox[0],
        r#"{"op":"run","id":"demo/find","args":{"term":"a\"b"}}"#
    );
}

#[test]
fn dropdown_inputs_offer_their_options_filter_and_can_be_skipped() {
    let mut s = State {
        page: Page::Arguments,
        command: "demo/find".to_owned(),
        fields: vec![
            dropdown(
                argument("colour", "Colour", true),
                &[("Red", "r"), ("Blue", "b")],
            ),
            dropdown(argument("size", "Size", false), &[("Large", "l")]),
        ],
        ..state(".")
    };
    refresh(&mut s);
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[0].title, "Red");
    s.query = "blu".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    submit_field(&mut s);
    assert_eq!((s.field, s.rows.len()), (1, 2));
    assert_eq!(s.rows[1].title, "Skip");
    s.selected = 1;
    submit_field(&mut s);
    assert!(s.outbox[0].contains(r#""args":{"colour":"b"}"#));
}

#[test]
fn a_dismissed_launcher_keeps_its_place_and_a_finished_action_starts_over() {
    let mut s = State {
        hotkey: true,
        catalog: builtins(),
        ..state(".")
    };
    navigate(&mut s, Page::Emoji);
    s.query = "smile".to_owned();
    dismiss(&mut s);
    assert!(s.hide);
    leave(&mut s);
    assert!(!s.visible && !s.dismissed);
    assert_eq!(s.page, Page::Emoji);
    assert_eq!(s.query, "smile");
    assert_eq!(patience(&s), 90_000_000_000);
    s.hide = true;
    leave(&mut s);
    assert_eq!(s.page, Page::Home);
    assert!(s.query.is_empty());
    assert_eq!(patience(&s), 20_000_000_000);
    navigate(&mut s, Page::Switcher);
    dismiss(&mut s);
    leave(&mut s);
    assert_eq!(s.page, Page::Home);
}

#[test]
fn native_settings_persist_without_saving_clipboard_contents() {
    let mut s = state(".");
    update_preference(&mut s, 16, true);
    update_preference(&mut s, 17, true);
    update_preference(&mut s, 18, false);
    s.clips.push("sample copied text".to_owned());
    let saved = serde_json::to_string(&s.settings).expect("encode settings");
    assert!(!saved.contains("sample copied text"));
    let restored: Settings = serde_json::from_str(&saved).expect("decode settings");
    assert!(restored.history && restored.light && !restored.glass);
    update_preference(&mut s, 17, false);
    assert!(s.clips.is_empty() && s.save);
}

#[test]
fn jobs_replace_older_ones_of_the_same_kind_and_drop_answers_nobody_waits_for() {
    let mut s = State {
        page: Page::Ask,
        asking: true,
        ask_id: 2,
        ..state("/me")
    };
    request_job(&mut s, job("ask", 1));
    request_job(&mut s, job("runtime", 0));
    request_job(&mut s, job("ask", 2));
    assert_eq!(s.jobs.len(), 2);
    let next = next_job(&mut s, lane("ask")).expect("queued question");
    assert_eq!(next.seq, 2);
    assert!(next_job(&mut s, lane("ask")).is_none());
    assert_eq!(s.jobs.len(), 1);
    finish_job(&mut s, &job("ask", 1), 0, "Old");
    assert!(s.asking && s.answer.is_empty());
    finish_job(&mut s, &job("ask", 2), 0, "Hello\n");
    assert!(!s.asking);
    assert_eq!(s.answer, "Hello");
    assert!(stale(&s, &job("ask", 2)));
}

#[test]
fn extensions_wait_for_their_download_and_report_when_it_fails() {
    let mut s = State {
        data: "/data".to_owned(),
        bridge: true,
        ..state("/me")
    };
    open_store(&mut s);
    fetch_runtime(&mut s);
    assert!(s.fetching && !s.outbox.is_empty());
    assert_eq!(s.jobs[0].kind, "runtime");
    finish_job(&mut s, &job("runtime", 0), 0, "");
    assert!(!s.fetching && !s.outbox.is_empty());
    fetch_runtime(&mut s);
    finish_job(&mut s, &job("runtime", 0), 1, "");
    assert!(!s.fetching && s.outbox.is_empty());
    assert!(s.notice.contains("connection"));
}

#[test]
fn only_navigation_on_unchanged_rows_skips_the_full_render() {
    let mut s = State {
        catalog: builtins(),
        ..state(".")
    };
    refresh(&mut s);
    assert!(selection_only(&s, 2) && selection_only(&s, 3) && selection_only(&s, 14));
    assert!(!selection_only(&s, 1) && !selection_only(&s, 4));
    s.changed = true;
    assert!(!selection_only(&s, 2));
    s.changed = false;
    for page in [Page::Clipboard, Page::Notes, Page::Product] {
        s.page = page;
        assert!(!selection_only(&s, 2), "{page:?}");
    }
    s.page = Page::Plugin;
    s.columns = 4;
    assert!(!selection_only(&s, 35));
    s.page = Page::Emoji;
    assert!(selection_only(&s, 36));
    s.detail = "Details".to_owned();
    assert!(!selection_only(&s, 36));
}

#[test]
fn debounced_searches_wait_for_their_deadline_without_delaying_active_workers() {
    assert_eq!(wait_until(1000, 1_000_000, 0), 1000);
    assert_eq!(wait_until(1000, 1_000_000, 61_000_000), 60);
    assert_eq!(wait_until(1000, 1_000_000, 351_000_000), 350);
    assert_eq!(wait_until(16, 1_000_000, 61_000_000), 16);
    assert_eq!(wait_until(500, 1_000_000, 1_000_001), 1);
    assert_eq!(wait_until(500, 1_000_000, 999_999), 1);
    let mut s = State {
        read_due: 1_000_000,
        ..state(".")
    };
    navigate(&mut s, Page::Files);
    assert_eq!(s.read_due, 0);
}
