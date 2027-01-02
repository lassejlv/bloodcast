use crate::app::native;
use crate::app::state::State;
use crate::extensions::protocol::Reply;

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub(crate) enum Tone {
    #[default]
    Info,
    Success,
    Failure,
    Working,
}

/// What the native toast reports next to its number: one of its buttons, or that it's gone.
const GONE: u64 = 3;

/// Reports an event in the toast window. Lasting page state belongs in `status`.
pub(crate) fn toast(s: &mut State, tone: Tone, text: &str) {
    release_toast(s, None);
    s.notice = text.to_owned();
    s.tone = tone;
    s.notified = true;
}

/// Ends a running toast that has no result to report.
pub(crate) fn settle(s: &mut State) {
    if s.tone == Tone::Working {
        toast(s, Tone::Info, "");
    }
}

/// Takes the buttons off the toast and tells the command behind them, which waits for that before it
/// ends.
fn release_toast(s: &mut State, button: Option<u64>) {
    s.toast_buttons.clear();
    let Some(owner) = s.toast_owner.take() else {
        return;
    };
    if std::mem::take(&mut s.toast_orphaned) {
        return;
    }
    let mut request = serde_json::json!({"op": "toast", "id": owner});
    if let Some(button) = button {
        request["action"] = button.into();
    }
    s.outbox.push(request.to_string());
}

/// The command on screen ended, so nobody is left to run the buttons of its toast.
pub(crate) fn orphan_toast(s: &mut State) {
    s.toast_orphaned = s.toast_owner.as_deref() == Some("");
}

/// The command that just left the screen goes on under another id.
pub(crate) fn adopt_toast(s: &mut State, id: &str) {
    if std::mem::take(&mut s.toast_orphaned) {
        s.toast_owner = Some(id.to_owned());
    }
}

/// Handles a click on a toast, or its end.
pub(crate) fn toast_event(s: &mut State, event: u64) {
    if event >> 2 != u64::from(s.toast_serial) || s.toast_owner.is_none() {
        return;
    }
    if event & 3 == GONE {
        release_toast(s, None);
        return;
    }
    release_toast(s, Some(event & 3));
    toast(s, Tone::Info, "");
}

pub(crate) fn plugin_toast(s: &mut State, response: &Reply) {
    // A command that replaces its own toast already knows, and would take the news for the new one.
    let same = s.toast_owner.as_ref() == Some(&response.id);
    s.toast_orphaned |= same;
    show_plugin_toast(s, response);
    if same && s.toast_owner.is_some() {
        s.toast_orphaned = false;
    }
    if !response.buttons.is_empty() {
        s.toast_buttons = response.buttons.iter().take(2).cloned().collect();
        s.toast_owner = Some(response.id.clone());
    }
}

fn show_plugin_toast(s: &mut State, response: &Reply) {
    if !response.error.is_empty() {
        toast(s, Tone::Failure, &response.error);
        return;
    }
    match response.style.as_str() {
        "hidden" => toast(s, Tone::Info, ""),
        "quiet" => s.status = response.message.clone(),
        "animated" => toast(s, Tone::Working, &response.message),
        "failure" => toast(s, Tone::Failure, &response.message),
        "success" => toast(s, Tone::Success, &response.message),
        _ => {
            if !response.message.is_empty() {
                toast(s, Tone::Info, &response.message);
            }
        }
    }
}

/// Shows a pending toast. A running toast leaves with the launcher and returns with it.
/// Results show either way.
pub(crate) fn present_toast(s: &mut State) {
    if s.toast_orphaned {
        // The text still counts.
        release_toast(s, None);
        s.notified = true;
    }
    let parked = s.tone == Tone::Working && !s.visible;
    if !s.notified && parked == s.parked {
        return;
    }
    s.notified = false;
    s.parked = parked;
    let tone = match s.tone {
        Tone::Info => 0,
        Tone::Success => 1,
        Tone::Failure => 2,
        Tone::Working => 3,
    };
    // Two bits of the event are the button, so the number has to fit in the rest.
    s.toast_serial = s.toast_serial.wrapping_add(1);
    native::toast(
        tone,
        if parked { b"" } else { s.notice.as_bytes() },
        s.toast_buttons.join("\n").as_bytes(),
        u32::from(s.toast_serial),
    );
}
