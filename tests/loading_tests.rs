use crate::app::actions::actions;
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::app::view::loading_results;
use crate::extensions::protocol::receive;
use crate::extensions::store::{open_store, query_market};
use crate::search::catalog::Row;

fn state() -> State {
    State {
        data: ".".to_owned(),
        assets: ".".to_owned(),
        home: ".".to_owned(),
        ..State::default()
    }
}

#[test]
fn store_placeholders_cannot_be_selected_and_survive_only_the_current_search() {
    let mut s = State {
        bridge: true,
        ..state()
    };
    open_store(&mut s);
    assert!(loading_results(&s) && actions(&s).is_empty());
    s.query = "git".to_owned();
    query_market(&mut s, false);
    receive(&mut s, r#"{"topic":"market","seq":1,"items":[]}"#);
    assert!(loading_results(&s));
    receive(&mut s, r#"{"topic":"market","seq":2,"items":[]}"#);
    assert!(!loading_results(&s) && s.rows.is_empty());
    query_market(&mut s, false);
    receive(
        &mut s,
        r#"{"topic":"market","seq":3,"items":[{"title":"GitHub"}]}"#,
    );
    query_market(&mut s, true);
    assert!(s.market_busy && !loading_results(&s));
    navigate(&mut s, Page::Home);
    assert!(!loading_results(&s));
}

#[test]
fn extension_and_file_loading_states_never_replace_usable_results() {
    let mut s = State {
        page: Page::Plugin,
        plugin: "Search".to_owned(),
        ..state()
    };
    refresh(&mut s);
    assert!(loading_results(&s));
    receive(&mut s, r#"{"loading":true,"grid":true,"columns":4}"#);
    assert!(loading_results(&s) && s.columns == 4);
    receive(&mut s, r#"{"loading":true,"items":[{"title":"First"}]}"#);
    assert!(!loading_results(&s));
    receive(&mut s, r#"{"items":[]}"#);
    assert!(!loading_results(&s));
    navigate(&mut s, Page::Files);
    s.file_due = 1;
    assert!(loading_results(&s));
    s.file_due = 0;
    s.file_active = true;
    assert!(loading_results(&s));
    s.rows.push(Row {
        title: "Report".to_owned(),
        id: "report".to_owned(),
        ..Row::default()
    });
    assert!(!loading_results(&s));
}
