use crate::app::r#loop::front_reply;
use crate::app::navigation::{back, leave_silent, navigate};
use crate::app::state::{Page, State};
use crate::extensions::commands::start_command;
use crate::extensions::protocol::receive;

fn running() -> State {
    let mut s = State {
        home: "/me".to_owned(),
        assets: ".".to_owned(),
        data: ".".to_owned(),
        bridge: true,
        hotkey: true,
        ..State::default()
    };
    navigate(&mut s, Page::Plugin);
    s.plugin = "Sample".to_owned();
    s.command = "sample/run".to_owned();
    start_command(&mut s);
    s.outbox.clear();
    s
}

fn asked(s: &State, op: &str) -> usize {
    let op = format!(r#"{{"op":"{op}"}}"#);
    s.outbox.iter().filter(|line| **line == op).count()
}

#[test]
fn escape_leaves_a_command_that_is_still_loading() {
    let mut s = running();
    s.query = "typed meanwhile".to_owned();
    back(&mut s);
    assert_eq!(s.page, Page::Home);
    assert_eq!((asked(&s, "close"), asked(&s, "back")), (1, 0));
}

#[test]
fn escape_leaves_a_command_that_never_answers() {
    let mut s = running();
    receive(&mut s, r#"{"items":[{"id":"a","title":"A"}],"depth":1}"#);
    back(&mut s);
    back(&mut s);
    assert_eq!((s.page, asked(&s, "back")), (Page::Plugin, 2));
    let due = s.leave_due;
    leave_silent(&mut s, due - 1);
    assert_eq!(s.page, Page::Plugin);
    receive(&mut s, r#"{"items":[{"id":"a","title":"A"}],"depth":1}"#);
    leave_silent(&mut s, due);
    assert_eq!((s.page, asked(&s, "close")), (Page::Home, 1));
    assert_eq!(s.leave_due, 0);
}

#[test]
fn a_command_that_answers_escape_keeps_its_page() {
    let mut s = running();
    receive(&mut s, r#"{"items":[{"id":"a","title":"A"}],"depth":1}"#);
    back(&mut s);
    receive(&mut s, r#"{"items":[{"id":"b","title":"B"}],"depth":0}"#);
    leave_silent(&mut s, u64::MAX);
    assert_eq!((s.page, s.depth), (Page::Plugin, 0));
}

#[test]
fn work_after_the_page_closed_keeps_the_bridge_busy_until_it_rests() {
    let mut s = running();
    receive(&mut s, r#"{"done":true,"hide":true,"message":""}"#);
    receive(&mut s, r#"{"topic":"busy"}"#);
    assert!(s.hide && s.tasks);
    assert_eq!((s.page, asked(&s, "close")), (Page::Home, 0));
    receive(
        &mut s,
        r#"{"topic":"notice","message":"Saved","style":"success"}"#,
    );
    assert_eq!(s.notice, "Saved");
    receive(&mut s, r#"{"topic":"rest"}"#);
    assert!(!s.tasks);
}

#[test]
fn a_command_can_close_the_launcher_and_keep_its_page() {
    let mut s = running();
    receive(&mut s, r#"{"items":[{"id":"a","title":"A"}]}"#);
    receive(&mut s, r#"{"topic":"hide"}"#);
    assert!(s.hide && s.dismissed);
    assert_eq!(s.page, Page::Plugin);

    let mut s = running();
    s.hotkey = false;
    receive(&mut s, r#"{"items":[{"id":"a","title":"A"}]}"#);
    receive(&mut s, r#"{"topic":"hide"}"#);
    assert!(!s.hide && s.rows.len() == 1);
}

#[test]
fn an_extension_can_replace_what_is_typed() {
    let mut s = running();
    receive(&mut s, r#"{"items":[],"input":""}"#);
    s.query = "hello".to_owned();
    receive(&mut s, r#"{"items":[],"input":""}"#);
    assert_eq!(s.query, "hello");
    receive(&mut s, r#"{"items":[],"input":"","reset":true}"#);
    assert_eq!(s.query, "");
}

#[test]
fn an_extension_can_move_the_cursor_to_a_row() {
    let mut s = running();
    let rows = r#""items":[{"id":"name","title":"Name"},{"id":"kind","title":"Kind"}]"#;
    receive(&mut s, &format!("{{{rows}}}"));
    s.selected = 1;
    receive(&mut s, &format!("{{{rows},\"selected\":0}}"));
    assert_eq!(s.selected, 1);
    receive(&mut s, &format!("{{{rows},\"selected\":0,\"jump\":true}}"));
    assert_eq!(s.selected, 0);
}

#[test]
fn concealed_copies_wait_for_the_clipboard_apart_from_files() {
    let mut s = running();
    receive(&mut s, r#"{"topic":"copy","text":"hunter2"}"#);
    assert_eq!(s.copy_pending, "hunter2");
    receive(
        &mut s,
        r#"{"topic":"copy-file","text":"/me/a.pdf","concealed":true}"#,
    );
    assert!(s.file_concealed && !s.file_paste);
    receive(&mut s, r#"{"topic":"copy-file","text":"/me/a.pdf"}"#);
    assert!(!s.file_concealed);
    assert!(s.notice.is_empty());
}

#[test]
fn commands_learn_which_app_is_behind_the_launcher() {
    let mut s = running();
    receive(&mut s, r#"{"topic":"frontmost","id":"sample/run"}"#);
    assert_eq!(s.fronts, ["sample/run"]);
    let reply = front_reply("a", "Notes\n/Notes.app\ncom.apple.Notes\n");
    let reply: serde_json::Value = serde_json::from_str(&reply).expect("valid JSON");
    assert_eq!(reply["app"]["bundleId"], "com.apple.Notes");
    assert_eq!(reply["app"]["name"], "Notes");
    assert!(front_reply("a", "").contains(r#""app":null"#));
}

/// Replaces the real clipboard, so only CI runs it. The Mac version is in `tests/macos`, on a
/// pasteboard of its own.
#[cfg(not(target_os = "macos"))]
#[test]
#[ignore = "replaces the clipboard"]
fn concealed_copies_carry_the_marks_of_the_system() {
    use crate::app::native;
    use std::process::{Command, Stdio};
    use std::time::{Duration, Instant};

    assert_ne!(native::open(), 0);
    let mut input = vec![0; 65_536];
    let file = std::env::current_exe().expect("this program");
    let file = file.to_str().expect("UTF-8 path").replace('\\', "/");
    for (kind, text, format) in [(0, "hunter2", "text"), (4, file.as_str(), "file")] {
        assert_eq!(native::copy_concealed(kind, text.as_bytes()), 1, "{format}");
        assert_eq!(
            native::rich(&mut input) & 255,
            2,
            "{format} stays out of ours"
        );
        let mut list = if cfg!(windows) {
            let mut list = Command::new("powershell.exe");
            list.args(["-NoProfile", "-STA", "-Command"]).arg(
                "Add-Type -AssemblyName System.Windows.Forms; \
                 [Windows.Forms.Clipboard]::GetDataObject().GetFormats()",
            );
            list
        } else {
            let mut list = Command::new("xclip");
            list.args(["-selection", "clipboard", "-o", "-t", "TARGETS"]);
            list
        };
        // The owner of the clipboard answers questions about it, which is this process.
        let mut child = list.stdout(Stdio::piped()).spawn().expect("list formats");
        let started = Instant::now();
        while child.try_wait().expect("list formats").is_none() {
            assert!(started.elapsed() < Duration::from_secs(60));
            native::poll(10, &mut input);
        }
        let found = child.wait_with_output().expect("formats").stdout;
        let found = String::from_utf8_lossy(&found);
        let marks: &[&str] = if cfg!(windows) {
            &[
                "ExcludeClipboardContentFromMonitorProcessing",
                "CanIncludeInClipboardHistory",
                "CanUploadToCloudClipboard",
            ]
        } else {
            &["x-kde-passwordManagerHint"]
        };
        for mark in marks {
            assert!(found.contains(mark), "{format} without {mark}: {found}");
        }
    }
    assert_eq!(native::copy(b"plain"), 1);
    assert_ne!(native::rich(&mut input) & 255, 2);
    native::close();
}
