use crate::app::actions::actions;
use crate::app::navigation::navigate;
use crate::app::state::{Page, State};
use crate::extensions::protocol::receive;
use crate::extensions::store::{open_store, query_market};

fn online(page: Page) -> State {
    State {
        data: ".".to_owned(),
        assets: ".".to_owned(),
        home: ".".to_owned(),
        bridge: true,
        page,
        ..State::default()
    }
}

fn can_install(s: &State) -> bool {
    actions(s).iter().any(|label| label == "Install Extension")
}

#[test]
fn store_ignores_out_of_order_searches_and_preserves_online_relevance() {
    let mut s = online(Page::Store);
    s.query = "spo".to_owned();
    query_market(&mut s, false);
    s.query = "spotify".to_owned();
    query_market(&mut s, false);
    assert_eq!(s.market_seq, 2);
    assert!(s.market_busy);
    receive(
        &mut s,
        r#"{"topic":"market","seq":1,"items":[{"title":"Stale"}]}"#,
    );
    assert!(s.market_busy && s.rows.is_empty());
    receive(
        &mut s,
        r#"{"topic":"market","seq":2,"items":[{"id":"player","title":"Music Player","downloads":"555K","remote":true,"available":true,"storeUrl":"https://www.raycast.com/example/player"},{"id":"other","title":"Spotify","remote":true}]}"#,
    );
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[0].title, "Music Player");
    assert_eq!(s.rows[0].info, "555K");
    assert!(can_install(&s));
    s.selected = 1;
    receive(
        &mut s,
        r#"{"topic":"artwork","seq":2,"items":[{"id":"player","avatar":"/local/path.png"}]}"#,
    );
    assert_eq!(s.selected, 1);
    assert_eq!(s.rows[0].avatar, "/local/path.png");
    assert!(!can_install(&s));
    navigate(&mut s, Page::Home);
    receive(
        &mut s,
        r#"{"topic":"market","seq":2,"items":[{"id":"old","title":"Stale"}]}"#,
    );
    assert!(s.market.is_empty() && s.page == Page::Home);
}

#[test]
fn loading_more_is_a_normal_row_in_the_same_section() {
    let mut s = online(Page::Store);
    query_market(&mut s, false);
    receive(
        &mut s,
        r#"{"topic":"market","seq":1,"more":true,"items":[{"id":"one","title":"One","remote":true}]}"#,
    );
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[1].id, "more-results");
    assert_eq!(s.rows[1].group, s.rows[0].group);
    assert_eq!(s.rows[1].icon, "arrow-down-circle");
}

#[test]
fn store_uses_the_local_collection_when_offline_and_searches_it_by_command() {
    let mut s = online(Page::Home);
    open_store(&mut s);
    receive(
        &mut s,
        r#"{"topic":"store","items":[{"id":"demo","title":"Local","commands":["Toolbox"]}]}"#,
    );
    s.query = "toolbox".to_owned();
    query_market(&mut s, false);
    receive(&mut s, r#"{"topic":"market","seq":2,"error":"Offline"}"#);
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].id, "demo");
    assert!(!s.market_busy);
}
