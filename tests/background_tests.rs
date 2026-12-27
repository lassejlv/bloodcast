use crate::app::navigation::{back, navigate, refresh};
use crate::app::state::{Page, State};
use crate::extensions::background::{interval_seconds, run_schedule, turn_off, turn_on};
use crate::extensions::commands::start_command;
use crate::extensions::manage::{adopt, forget_extension, managed_extensions, set_extension};
use crate::extensions::protocol::receive;
use crate::search::catalog::{Kind, Row, builtins};

const SECOND: u64 = 1_000_000_000;

fn extension(id: &str, title: &str) -> Row {
    Row {
        id: id.to_owned(),
        title: title.to_owned(),
        kind: Kind::Extension,
        ..Row::default()
    }
}

fn scheduled() -> State {
    let mut catalog = builtins();
    catalog.push(Row {
        bar: true,
        every: 60,
        ..extension("coffee/index", "Coffee")
    });
    catalog.push(Row {
        every: 60,
        ..extension("coffee/status", "Status")
    });
    catalog.push(extension("coffee/list", "List"));
    State {
        home: "/me".to_owned(),
        assets: ".".to_owned(),
        data: ".".to_owned(),
        bridge: true,
        catalog,
        ..State::default()
    }
}

fn in_catalog(s: &State, id: &str) -> bool {
    s.catalog.iter().any(|row| row.id == id)
}

#[test]
fn intervals_follow_raycasts_units_and_minimum() {
    for (text, seconds) in [
        ("1s", 10),
        ("90s", 90),
        ("5m", 300),
        ("2h", 7200),
        ("1d", 86400),
        ("", 0),
        ("m", 0),
        ("5x", 0),
        ("0m", 0),
    ] {
        assert_eq!(interval_seconds(text), seconds, "interval {text:?}");
    }
}

#[test]
fn background_commands_start_only_after_the_user_runs_them_then_repeat() {
    let mut s = scheduled();
    run_schedule(&mut s, SECOND);
    assert!(s.outbox.is_empty());
    s.command = "coffee/list".to_owned();
    start_command(&mut s);
    assert!(s.settings.background.is_empty());
    s.command = "coffee/index".to_owned();
    start_command(&mut s);
    assert_eq!(s.settings.background, ["coffee/index"]);
    assert!(s.save);
    s.outbox.clear();
    run_schedule(&mut s, 2 * SECOND);
    assert!(s.outbox.is_empty());
    assert_eq!(s.schedule_at, 5 * SECOND);
    run_schedule(&mut s, 5 * SECOND);
    assert_eq!(s.outbox.len(), 1);
    assert!(s.outbox[0].contains("\"refresh\"") && s.tasks);
    s.outbox.clear();
    run_schedule(&mut s, 60 * SECOND);
    assert!(s.outbox.is_empty());
    run_schedule(&mut s, 65 * SECOND);
    assert_eq!(s.outbox.len(), 1);
}

#[test]
fn saved_menu_bar_items_return_at_launch_and_leave_when_turned_off_or_uninstalled() {
    let mut s = scheduled();
    s.settings.background.push("coffee/index".to_owned());
    run_schedule(&mut s, SECOND);
    assert_eq!(s.outbox.len(), 1);
    assert!(s.outbox[0].contains("\"restore\""));
    receive(&mut s, r#"{"topic":"bar","id":"coffee/index","view":"{}"}"#);
    assert_eq!(s.bars.len(), 1);
    assert_eq!(s.bars[0].view, "{}");
    s.bars.clear();
    turn_off(&mut s, "coffee/index");
    assert!(s.settings.background.is_empty());
    assert_eq!(s.bars.len(), 1);
    assert!(s.bars[0].view.is_empty());
    s.bars.clear();
    turn_on(&mut s, "coffee/index");
    s.catalog.retain(|row| row.id != "coffee/index");
    s.schedule_at = 0;
    run_schedule(&mut s, 2 * SECOND);
    assert_eq!(s.bars.len(), 1);
    assert!(s.bars[0].view.is_empty());
}

#[test]
fn questions_and_selections_wait_for_the_loop_without_touching_the_page() {
    let mut s = scheduled();
    s.changed = false;
    receive(&mut s, r#"{"topic":"ai","seq":7}"#);
    receive(&mut s, r#"{"topic":"selection"}"#);
    assert_eq!(s.questions, [7]);
    assert_eq!(s.selections, [""]);
    assert!(!s.changed);
}

#[test]
fn disabled_extensions_and_commands_disappear_from_search_but_stay_manageable() {
    let mut s = scheduled();
    let mut rows: Vec<Row> = s
        .catalog
        .iter()
        .filter(|row| row.kind == Kind::Extension)
        .map(|row| Row {
            keywords: "Coffee".to_owned(),
            ..row.clone()
        })
        .collect();
    rows.push(Row {
        keywords: "Other".to_owned(),
        ..extension("other/run", "Other Run")
    });
    adopt(&mut s, rows);
    assert!(s.managed);
    assert_eq!(managed_extensions(&s).len(), 2);
    set_extension(&mut s, "coffee/list", false);
    assert!(!in_catalog(&s, "coffee/list") && in_catalog(&s, "coffee/index"));
    set_extension(&mut s, "coffee", false);
    assert!(!in_catalog(&s, "coffee/index") && s.save);
    assert_eq!(s.installed.len(), 4);
    navigate(&mut s, Page::Extensions);
    assert_eq!(s.rows[0].title, "Coffee");
    assert_eq!(s.rows[0].info, "Disabled");
    assert_eq!(s.rows[1].title, "Other");
    s.extension = "coffee".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows[0].actions, ["Enable Command"]);
    assert_eq!(s.rows[s.rows.len() - 1].title, "Uninstall Extension…");
    set_extension(&mut s, "coffee/list", true);
    assert!(s.settings.disabled.is_empty() && in_catalog(&s, "coffee/index"));
    back(&mut s);
    assert!(s.page == Page::Extensions && s.extension.is_empty());
    assert_eq!(s.rows[s.selected as usize].id, "extension:coffee");
    s.query = "status".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].title, "Coffee");
}

#[test]
fn uninstalling_forgets_switches_and_background_work() {
    let mut s = scheduled();
    s.settings.disabled = ["coffee", "coffee/list", "coffeehouse/list"]
        .map(String::from)
        .to_vec();
    s.settings.background = ["coffee/index", "other/run"].map(String::from).to_vec();
    forget_extension(&mut s, "coffee");
    assert_eq!(s.settings.disabled, ["coffeehouse/list"]);
    assert_eq!(s.settings.background, ["other/run"]);
}

#[test]
fn background_messages_leave_the_open_page_alone_and_a_launch_opens_the_new_command() {
    let mut s = scheduled();
    navigate(&mut s, Page::Files);
    s.changed = false;
    s.listing = true;
    receive(
        &mut s,
        r#"{"topic":"subtitle","id":"coffee/status","text":"Awake"}"#,
    );
    receive(&mut s, r#"{"topic":"rest"}"#);
    assert!(s.page == Page::Files && !s.changed && s.listing && !s.tasks);
    assert!(
        s.catalog
            .iter()
            .any(|row| row.id == "coffee/status" && row.subtitle == "Awake")
    );
    s.listing = false;
    receive(
        &mut s,
        r#"{"topic":"launch","id":"coffee/list","title":"List"}"#,
    );
    assert!(s.page == Page::Plugin && s.summoned);
    assert_eq!(s.command, "coffee/list");
    assert_eq!(s.plugin, "List");
    assert!(!s.outbox.iter().any(|line| line.contains("\"close\"")));
}
