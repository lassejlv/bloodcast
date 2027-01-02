use crate::app::bindings::set_hotkey;
use crate::app::navigation::refresh;
use crate::app::state::{Page, State};
use crate::features::emoji::picker::skin_tones;

/// the home row the emoji shortcut opens
pub(crate) const EMOJI_COMMAND: &str = "emoji";

/// send the emoji page its current values
///
/// @param s app state
/// @param note about the last change, or empty
/// @param failed whether the note says why the change didn't apply
pub(crate) fn send_emoji_settings(s: &State, note: &str, failed: bool) {
    #[cfg(target_os = "macos")]
    crate::app::native::emoji_settings(
        u32::try_from(s.settings.skin_tone).unwrap_or(0),
        u32::try_from(s.settings.emoji.len()).unwrap_or(u32::MAX),
        crate::app::bindings::binding(&s.settings, EMOJI_COMMAND)
            .hotkey
            .as_bytes(),
        note.as_bytes(),
        crate::app::native::flag(failed),
    );
    #[cfg(not(target_os = "macos"))]
    let _ = (s, note, failed);
}

/// apply a change from the emoji page in settings
///
/// @param s app state
/// @param kind 58 sets the shortcut, 59 the skin tone and 60 forgets frequently used emoji
/// @param index skin tone for 59
/// @param text shortcut for 58, empty to remove it
pub(crate) fn emoji_settings_event(s: &mut State, kind: u32, index: u64, text: Option<&str>) {
    let mut note = String::new();
    let mut failed = false;
    match (kind, text) {
        (58, Some(keys)) => match set_hotkey(s, EMOJI_COMMAND, keys.trim_ascii()) {
            Ok(notice) => note = notice.unwrap_or_default(),
            Err(reason) => {
                note = reason;
                failed = true;
            }
        },
        (59, _) if index < skin_tones().len() as u64 => {
            s.settings.skin_tone = index;
            s.save = true;
        }
        (60, _) => {
            s.settings.emoji.clear();
            s.save = true;
        }
        _ => return,
    }
    // the launcher can be open next to settings
    if s.page == Page::Emoji {
        let at = s.selected;
        refresh(s);
        s.selected = at.min(s.rows.len().saturating_sub(1) as u64);
        s.changed = true;
    }
    send_emoji_settings(s, &note, failed);
}
