use crate::app::navigation::navigate;
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast, toast_event};
use crate::app::view::is_compact;
use crate::extensions::protocol::receive;
use crate::search::catalog::builtins;

fn state() -> State {
    State {
        home: "/me".to_owned(),
        assets: ".".to_owned(),
        data: ".".to_owned(),
        catalog: builtins(),
        ..State::default()
    }
}

#[test]
fn extension_toasts_keep_their_tone_and_leave_page_state_in_the_footer() {
    let mut s = state();
    navigate(&mut s, Page::Plugin);
    s.plugin = "Upload".to_owned();
    s.status = "Loading…".to_owned();
    receive(
        &mut s,
        r#"{"topic":"toast","message":"Uploading","style":"animated"}"#,
    );
    assert_eq!(s.page, Page::Plugin);
    assert!(s.notified);
    assert_eq!(s.tone, Tone::Working);
    assert_eq!(s.notice, "Uploading");
    s.notified = false;
    receive(&mut s, r#"{"items":[{"title":"One"}]}"#);
    assert!(!s.notified && s.status.is_empty());
    assert_eq!(s.tone, Tone::Working);
    receive(
        &mut s,
        r#"{"items":[],"message":"No network","style":"failure"}"#,
    );
    assert!(s.notified);
    assert_eq!(s.tone, Tone::Failure);
    assert_eq!(s.notice, "No network");
    s.notified = false;
    receive(
        &mut s,
        r#"{"done":true,"message":"Copied to Clipboard","style":"quiet"}"#,
    );
    assert_eq!(s.page, Page::Home);
    assert!(!s.notified);
    assert_eq!(s.status, "Copied to Clipboard");
}

#[test]
fn extensions_can_copy_and_paste_files() {
    let mut s = state();
    receive(&mut s, r#"{"topic":"copy-file","text":"/me/a.gif"}"#);
    assert!(s.file_pending.is_empty());
    navigate(&mut s, Page::Plugin);
    receive(&mut s, r#"{"topic":"copy-file","text":"/me/a.gif"}"#);
    assert_eq!(s.page, Page::Plugin);
    assert_eq!(s.file_pending, "/me/a.gif");
    assert!(!s.file_paste);
    receive(&mut s, r#"{"topic":"paste-file","text":"/me/b.gif"}"#);
    assert_eq!(s.file_pending, "/me/b.gif");
    assert!(s.file_paste);
}

#[test]
fn a_running_extension_toast_ends_when_its_command_is_left_or_finishes_silently() {
    let mut s = state();
    for leave in [true, false] {
        navigate(&mut s, Page::Plugin);
        s.plugin = "Upload".to_owned();
        toast(&mut s, Tone::Working, "Uploading");
        if leave {
            navigate(&mut s, Page::Home);
        } else {
            receive(&mut s, r#"{"done":true,"message":""}"#);
        }
        assert_eq!(s.page, Page::Home);
        assert!(s.notified && s.notice.is_empty());
        assert_ne!(s.tone, Tone::Working);
    }
    toast(&mut s, Tone::Failure, "Couldn’t save");
    navigate(&mut s, Page::Files);
    assert_eq!(s.notice, "Couldn’t save");
    assert_eq!(s.tone, Tone::Failure);
}

#[test]
fn store_results_reach_the_user_after_they_leave_the_store() {
    let mut s = State {
        bridge: true,
        ..state()
    };
    toast(&mut s, Tone::Working, "Installing Base64…");
    receive(&mut s, r#"{"topic":"store","message":"Installed Base64."}"#);
    assert_eq!(s.page, Page::Home);
    assert_eq!(s.tone, Tone::Success);
    assert_eq!(s.notice, "Installed Base64.");
}

#[test]
fn compact_mode_covers_only_an_untouched_home_screen() {
    let mut s = state();
    navigate(&mut s, Page::Home);
    assert!(!is_compact(&s));
    s.settings = serde_json::from_str(r#"{"compact":true}"#).expect("settings with defaults");
    assert!(is_compact(&s));
    s.query = "a".to_owned();
    assert!(!is_compact(&s));
    s.query.clear();
    s.filter = 1;
    assert!(!is_compact(&s));
    s.filter = 0;
    s.expanded = true;
    assert!(!is_compact(&s));
    navigate(&mut s, Page::Calculator);
    assert!(!is_compact(&s));
    navigate(&mut s, Page::Home);
    assert!(is_compact(&s));
}

#[test]
fn only_active_commands_that_request_dismissal_hide_the_launcher() {
    let mut s = state();
    receive(&mut s, r#"{"done":true,"hide":true}"#);
    assert!(!s.hide);
    navigate(&mut s, Page::Plugin);
    receive(&mut s, r#"{"done":true}"#);
    assert_eq!(s.page, Page::Home);
    assert!(!s.hide);
    navigate(&mut s, Page::Plugin);
    receive(
        &mut s,
        r#"{"done":true,"hide":true,"message":"Playback changed"}"#,
    );
    assert_eq!(s.page, Page::Home);
    assert!(s.hide);
    assert_eq!(s.notice, "Playback changed");
}

#[test]
fn no_view_commands_skip_loading_and_home_frames_before_closing() {
    use crate::app::r#loop::should_render;
    use crate::extensions::commands::start_command;

    let mut s = state();
    s.visible = true;
    s.bridge = true;
    s.listing = true;
    receive(
        &mut s,
        r#"{"items":[{"id":"player/play","title":"Play","mode":"no-view"},{"id":"player/list","title":"List","mode":"view"}]}"#,
    );
    navigate(&mut s, Page::Plugin);
    s.command = "player/play".to_owned();
    start_command(&mut s);
    assert!(!should_render(&s));
    receive(&mut s, r#"{"done":true,"hide":true}"#);
    assert!(s.hide && !should_render(&s));
    s.hide = false;
    navigate(&mut s, Page::Plugin);
    s.command = "player/list".to_owned();
    start_command(&mut s);
    assert!(should_render(&s));
}

/// A page with a toast that has two buttons, shown as toast number 7.
fn offering() -> State {
    let mut s = State {
        bridge: true,
        ..state()
    };
    navigate(&mut s, Page::Plugin);
    s.plugin = "Upload".to_owned();
    receive(
        &mut s,
        r#"{"items":[{"title":"One"}],"message":"Upload failed","style":"failure","buttons":["Retry","Copy","Third"]}"#,
    );
    s.toast_serial = 7;
    s.outbox.clear();
    s
}

#[test]
fn toast_buttons_reach_the_command_that_offered_them_once() {
    let mut s = offering();
    assert_eq!(s.toast_buttons, ["Retry", "Copy"]);
    toast_event(&mut s, 6 << 2 | 1);
    assert!(s.outbox.is_empty());
    toast_event(&mut s, 7 << 2 | 1);
    toast_event(&mut s, 7 << 2 | 1);
    assert_eq!(s.outbox, [r#"{"action":1,"id":"","op":"toast"}"#]);
    assert!(s.notified && s.notice.is_empty() && s.toast_buttons.is_empty());
}

#[test]
fn a_command_hears_when_its_toast_is_gone_but_not_when_it_replaced_it_itself() {
    let gone = r#"{"id":"","op":"toast"}"#;
    let mut s = offering();
    toast_event(&mut s, 7 << 2 | 3);
    assert_eq!(s.outbox, [gone]);

    let mut s = offering();
    toast(&mut s, Tone::Info, "Something else");
    assert_eq!(s.outbox, [gone]);

    let mut s = offering();
    receive(&mut s, r#"{"items":[{"title":"One"}]}"#);
    assert_eq!(s.toast_buttons.len(), 2);
    receive(
        &mut s,
        r#"{"items":[],"message":"Retrying","style":"animated","buttons":["Stop"]}"#,
    );
    assert_eq!(s.toast_buttons, ["Stop"]);
    receive(
        &mut s,
        r#"{"items":[],"message":"Uploaded","style":"success"}"#,
    );
    assert!(s.toast_buttons.is_empty() && s.outbox.is_empty());
}

#[test]
fn toast_buttons_follow_a_command_that_goes_on_and_leave_with_one_that_ends() {
    let mut s = offering();
    receive(&mut s, r#"{"done":true,"message":""}"#);
    assert!(s.toast_orphaned);
    receive(&mut s, r#"{"topic":"busy","id":"a/b#1"}"#);
    assert!(!s.toast_orphaned);
    toast_event(&mut s, 7 << 2);
    assert_eq!(s.outbox, [r##"{"action":0,"id":"a/b#1","op":"toast"}"##]);

    let mut s = offering();
    navigate(&mut s, Page::Home);
    assert!(s.toast_orphaned && s.notice == "Upload failed");
    receive(
        &mut s,
        r#"{"topic":"notice","id":"c/d","message":"Created","style":"success","buttons":["Open"]}"#,
    );
    assert!(!s.toast_orphaned);
    assert_eq!(s.toast_owner.as_deref(), Some("c/d"));
}

#[test]
fn dialogs_carry_the_buttons_icon_and_choice_of_the_extension() {
    let mut s = offering();
    receive(
        &mut s,
        r#"{"topic":"confirm","title":"Empty?","message":"","text":"Empty","cancel":"Keep It","icon":"{}","remember":true}"#,
    );
    let question = s.question.expect("a question");
    assert_eq!((&*question.cancel, &*question.icon), ("Keep It", "{}"));
    assert!(question.remember && !question.destructive);
}
