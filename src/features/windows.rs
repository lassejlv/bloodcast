use crate::app::commands::open_path;
use crate::app::native;
use crate::app::state::State;
use crate::app::toasts::{Tone, toast};
use crate::search::catalog::Row;

const LABELS: [&str; 16] = [
    "Left Half",
    "Right Half",
    "Top Half",
    "Bottom Half",
    "Top Left Quarter",
    "Top Right Quarter",
    "Bottom Left Quarter",
    "Bottom Right Quarter",
    "Maximize",
    "Center",
    "Restore Window",
    "Next Display",
    "Previous Display",
    "Left Third",
    "Center Third",
    "Right Third",
];

pub(crate) fn window_rows() -> Vec<Row> {
    let mac = cfg!(target_os = "macos").then_some("Center Half");
    (1..)
        .zip(LABELS.into_iter().chain(mac))
        .map(|(action, label)| Row {
            id: format!("window:{action}"),
            title: label.into(),
            subtitle: "Window Management".into(),
            icon: if label == "Maximize" {
                "maximize"
            } else {
                "window"
            }
            .into(),
            keywords: "snap resize tile monitor display screen".into(),
            window_action: action,
            ..Row::default()
        })
        .collect()
}

pub(crate) fn move_window(s: &mut State, action: u32) {
    match native::window(action) {
        0 => toast(s, Tone::Failure, "Select another app’s window first"),
        1 => s.hide = true,
        2 => toast(
            s,
            Tone::Failure,
            "Window management isn’t available on this desktop",
        ),
        4 => {
            let allowed = native::confirm(
                "Allow window management?".as_bytes(),
                "Bloodcast needs Accessibility access to move other apps’ windows. You can grant access in System Settings.".as_bytes(),
                "Open Settings".as_bytes(),
                0,
            );
            if allowed == 1 {
                open_path(
                    "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility",
                    false,
                    false,
                );
            }
        }
        _ => toast(s, Tone::Failure, "This window couldn’t be moved or resized"),
    }
}
