use crate::app::actions::actions;
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::features::emoji::picker::{emoji_step, emoji_used};
use crate::features::emoji::search::{Related, load_emoji};
use crate::features::emoji::settings::emoji_settings_event;

const PICKER: &str = "
😀\tgrinning face\tSmileys & People\t\t10\tcheerful happy smile
👍\tthumbs up\tSmileys & People\t👍🏻\t6\t+1 good yes
💘\theart with arrow\tSmileys & People\t\t6\tlove cupid
❤️\tred heart\tSmileys & People\t\t6\tlove
🐱\tcat face\tAnimals & Nature\t\t6\tpet
🦄\tunicorn\tAnimals & Nature\t\t10\tface
🫪\tdistorted face\tAnimals & Nature\t\t170\tnew
broken line
";

fn picker() -> State {
    let mut s = State {
        data: ".".into(),
        assets: ".".into(),
        home: ".".into(),
        capabilities: 16,
        ..State::default()
    };
    load_emoji(&mut s, PICKER, "", 160);
    navigate(&mut s, Page::Emoji);
    s
}

fn search(s: &mut State, query: &str) {
    s.query = query.into();
    refresh(s);
}

#[test]
fn emoji_load_by_version_and_group_in_unicode_order() {
    let s = picker();
    assert_eq!(s.emojis.len(), 6);
    assert_eq!(s.rows.len(), 6);
    assert_eq!(s.rows[0].id, "😀");
    assert_eq!(s.rows[0].title, "Grinning Face");
    assert_eq!(s.rows[4].group, "Animals & Nature");
    assert_eq!(actions(&s), ["Paste", "Copy to Clipboard"]);
}

#[test]
fn emoji_search_ranks_names_above_keywords_and_needs_every_word() {
    let mut s = picker();
    search(&mut s, "heart");
    assert_eq!(s.rows.len(), 2);
    assert_eq!(s.rows[0].id, "❤️");
    search(&mut s, "Thumbs up");
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].id, "👍");
    search(&mut s, "love red");
    assert_eq!(s.rows.len(), 1);
    assert_eq!(s.rows[0].group, "Results");
    search(&mut s, "+1");
    assert_eq!(s.rows[0].id, "👍");
    search(&mut s, "zebra");
    assert!(s.rows.is_empty());
}

#[test]
fn used_emoji_come_first_and_skin_tones_apply_only_where_they_exist() {
    let mut s = picker();
    emoji_used(&mut s, "🐱");
    emoji_used(&mut s, "👍");
    emoji_used(&mut s, "👍");
    s.settings.skin_tone = 5;
    refresh(&mut s);
    assert_eq!(s.rows[0].id, "👍🏿");
    assert_eq!(s.rows[0].group, "Frequently Used");
    assert_eq!(s.rows[0].preview, "👍");
    assert_eq!(s.rows[1].id, "🐱");
    assert_eq!(s.rows.len(), 8);
    let labels = actions(&s);
    assert!(labels.iter().any(|label| label == "Default Skin Tone"));
    assert!(!labels.iter().any(|label| label == "Dark Skin Tone"));
}

#[test]
fn vertical_movement_keeps_its_column_across_uneven_sections() {
    let mut s = picker();
    s.columns = 3;
    s.selected = 1;
    emoji_step(&mut s, true);
    assert_eq!(s.selected, 3);
    s.selected = 3;
    emoji_step(&mut s, true);
    assert_eq!(s.selected, 4);
    s.selected = 5;
    emoji_step(&mut s, true);
    assert_eq!(s.selected, 5);
    emoji_step(&mut s, false);
    assert_eq!(s.selected, 3);
    emoji_step(&mut s, false);
    assert_eq!(s.selected, 0);
    emoji_step(&mut s, false);
    assert_eq!(s.selected, 0);
}

#[test]
fn emoji_search_understands_meaning_phrases_and_filler_words() {
    let mut s = picker();
    let text = "
😀\tgrinning face\tSmileys & People\t\t10\tcheerful happy smile
😴\tsleeping face\tSmileys & People\t\t10\tbed good night zzz
🎂\tbirthday cake\tFood & Drink\t\t6\tcelebration pastry
🎉\tparty popper\tActivity\t\t6\tbirthday tada
🚀\trocket\tTravel & Places\t\t6\tlaunch space
👍\tthumbs up\tSmileys & People\t👍🏻\t6\t+1 good yes
";
    let meanings = "
🎉 🎂\tcelebrate, yay
🎂 🎉\thappy birthday
🚀 🎉\tdeploy, ship it
😴\ttired, good night
😀 👻\t:d, :)
";
    load_emoji(&mut s, text, meanings, 160);
    for (query, glyph) in [
        ("celebrating", "🎉"),
        ("happy birthday", "🎂"),
        ("happy birthd", "🎂"),
        ("Ship it!", "🚀"),
        ("i am so tired today", "😴"),
        (":D", "😀"),
        (":)", "😀"),
        (":thumbs_up:", "👍"),
        ("thumbsup", "👍"),
        ("birtday cake", "🎂"),
        ("deplyo", "🚀"),
        ("rokcet", "🚀"),
        ("rockets", "🚀"),
        ("deploy unknownword", "🚀"),
    ] {
        search(&mut s, query);
        assert_eq!(
            s.rows.first().map(|row| row.id.as_str()),
            Some(glyph),
            "query {query:?}"
        );
    }
    for nothing in ["qqqq", "xylophone", "zz9"] {
        search(&mut s, nothing);
        assert!(s.rows.is_empty(), "query {nothing:?}");
    }
}

#[test]
fn related_words_from_the_system_fill_gaps_in_the_emoji_keywords() {
    let mut s = picker();
    search(&mut s, "kitten");
    assert!(s.rows.is_empty());
    s.related = vec![Related {
        word: "kitten".into(),
        close: vec!["pet".into(), "love".into()],
    }];
    refresh(&mut s);
    assert_eq!(s.rows.len(), 3);
    assert_eq!(s.rows[0].id, "🐱");
}

#[test]
fn emoji_settings_change_the_tone_forget_frequent_ones_and_refuse_bare_shortcuts() {
    let mut s = picker();
    emoji_used(&mut s, "😀");
    emoji_settings_event(&mut s, 59, 3, None);
    assert_eq!(s.settings.skin_tone, 3);
    assert!(s.rows.iter().any(|row| row.id == "👍🏽"));
    emoji_settings_event(&mut s, 59, 6, None);
    assert_eq!(s.settings.skin_tone, 3);
    emoji_settings_event(&mut s, 60, 0, None);
    assert!(s.settings.emoji.is_empty());
    emoji_settings_event(&mut s, 58, 0, Some("Space"));
    assert!(s.settings.bindings.is_empty());
}
