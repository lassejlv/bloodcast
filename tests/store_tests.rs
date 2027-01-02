use crate::app::actions::actions;
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::extensions::manage::adopt;
use crate::extensions::protocol::receive;
use crate::extensions::store::{open_store, query_market};
use crate::search::catalog::{Kind, Row};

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

fn with_installed(page: Page) -> State {
    let command = |id: &str, title: &str| Row {
        id: id.to_owned(),
        title: title.to_owned(),
        keywords: id.split('/').next().unwrap_or_default().to_owned(),
        kind: Kind::Extension,
        ..Row::default()
    };
    let mut s = online(Page::Home);
    adopt(
        &mut s,
        vec![
            command("player/play", "Play"),
            command("weather/now", "Now"),
        ],
    );
    navigate(&mut s, page);
    s
}

#[test]
fn updates_are_asked_for_when_extensions_are_shown_and_then_rest() {
    let asked = |s: &State| {
        s.outbox
            .iter()
            .filter(|line| *line == r#"{"op":"updates"}"#)
            .count()
    };
    let mut s = with_installed(Page::Extensions);
    assert_eq!(asked(&s), 1);
    receive(&mut s, r#"{"topic":"updates","items":[{"id":"player"}]}"#);
    open_store(&mut s);
    assert_eq!(asked(&s), 1);
    receive(
        &mut s,
        r#"{"topic":"updates","items":[],"error":"Couldn’t check for updates."}"#,
    );
    navigate(&mut s, Page::Extensions);
    assert_eq!(asked(&s), 2);
}

#[test]
fn an_update_shows_in_the_store_and_on_the_extensions_page() {
    let mut s = with_installed(Page::Extensions);
    s.selected = 1;
    assert_eq!(s.rows[0].info, "");
    receive(
        &mut s,
        r#"{"topic":"updates","items":[{"id":"player"},{"id":"weather","changed":true}]}"#,
    );
    assert_eq!(s.selected, 1);
    assert_eq!(s.rows[0].info, "Update Available");
    assert_eq!(s.rows[0].actions[1], "Update Extension");
    assert_eq!(s.rows[1].info, "Reinstall Needed");
    assert_eq!(s.rows[1].actions[1], "Reinstall Extension");
    s.extension = "player".to_owned();
    refresh(&mut s);
    assert_eq!(s.rows[1].title, "Update Extension");

    open_store(&mut s);
    receive(
        &mut s,
        r#"{"topic":"market","seq":1,"items":[{"id":"player","title":"Player","remote":true,"available":true,"installed":true,"managed":true},{"id":"other","title":"Other","remote":true,"available":true}]}"#,
    );
    assert_eq!(s.rows[0].info, "Update Available");
    assert!(actions(&s).iter().any(|label| label == "Update Extension"));
    assert!(!can_install(&s));
    s.selected = 1;
    assert!(!actions(&s).iter().any(|label| label == "Update Extension"));
}

#[test]
fn an_update_keeps_what_belongs_to_an_extension_and_restarts_its_background_commands() {
    let mut s = with_installed(Page::Extensions);
    s.settings.background = ["player/play", "weather/now"].map(String::from).to_vec();
    s.settings.disabled = vec!["player/other".to_owned()];
    let settings = s.settings.clone();
    receive(
        &mut s,
        r#"{"topic":"updates","items":[{"id":"player"},{"id":"weather"}]}"#,
    );
    s.store_busy = true;
    s.outbox.clear();
    receive(
        &mut s,
        r#"{"topic":"release","id":"player","installed":true,"error":"Download failed."}"#,
    );
    assert!(!s.store_busy && s.updates.len() == 2 && s.outbox.is_empty());
    receive(
        &mut s,
        r#"{"topic":"release","id":"player","installed":true,"message":"Updated Player."}"#,
    );
    assert_eq!(s.updates.len(), 1);
    assert_eq!(s.settings.background, settings.background);
    assert_eq!(s.settings.disabled, settings.disabled);
    assert!(s.outbox[0].starts_with(r#"{"op":"refresh","id":"player/play""#));
    assert_eq!(s.outbox[1], r#"{"op":"store","id":""}"#);
    assert_eq!(s.rows[0].info, "");

    s.selected = 1;
    receive(&mut s, r#"{"topic":"store","items":[]}"#);
    receive(
        &mut s,
        r#"{"items":[{"id":"player/play","title":"Play","subtitle":"Player"},{"id":"weather/now","title":"Now","subtitle":"Weather"}]}"#,
    );
    assert_eq!(s.rows[1].title, "Weather");
    assert_eq!(s.selected, 1);
}
