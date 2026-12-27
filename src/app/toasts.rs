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

/// Reports an event in the toast window. Lasting page state belongs in `status`.
pub(crate) fn toast(s: &mut State, tone: Tone, text: &str) {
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

pub(crate) fn plugin_toast(s: &mut State, response: &Reply) {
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
    native::toast(tone, if parked { b"" } else { s.notice.as_bytes() });
}
