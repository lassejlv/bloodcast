//! System commands such as Shut Down and Empty Trash, and removing apps.

use std::process::Stdio;

use crate::app::commands::open_path;
use crate::app::jobs::{Finished, PipeChild, argv_command, self_path};
use crate::app::native::{self, flag, on_windows};
use crate::app::navigation::refresh;
use crate::app::state::State;
use crate::app::toasts::{Tone, toast};
use crate::search::catalog::{Kind, Row};
use crate::search::index::changed_app_keys;

/// Stands for the running program until [`start_system`] fills in its path.
const OWN_PROGRAM: &str = "bloodcast";

pub(crate) fn trash_name() -> String {
    if on_windows() { "Recycle Bin" } else { "Trash" }.to_owned()
}

/// Every system command this system can run.
pub(crate) fn system_rows() -> Vec<Row> {
    let trash = trash_name();
    let open_trash = format!("Open {trash}");
    let empty_trash = format!("Empty {trash}");
    [
        (
            "system:shutdown",
            "Shut Down",
            "power",
            "shutdown power off turn off computer",
        ),
        ("system:restart", "Restart", "rotate-cw", "reboot computer"),
        ("system:logout", "Log Out", "door", "logout sign out"),
        ("system:sleep", "Sleep", "moon", "suspend computer"),
        ("system:lock", "Lock Screen", "lock", "lockscreen"),
        (
            "system:displays",
            "Sleep Displays",
            "monitor-off",
            "turn off screen monitor",
        ),
        (
            "system:saver",
            "Start Screen Saver",
            "monitor",
            "screensaver",
        ),
        (
            "system:appearance",
            "Toggle System Appearance",
            "sun",
            "dark mode light mode theme",
        ),
        (
            "system:mute",
            "Toggle Mute",
            "volume-off",
            "unmute sound audio volume",
        ),
        (
            "system:volume-up",
            "Turn Volume Up",
            "volume-plus",
            "louder sound audio",
        ),
        (
            "system:volume-down",
            "Turn Volume Down",
            "volume-minus",
            "quieter sound audio",
        ),
        (
            "system:trash",
            open_trash.as_str(),
            "trash",
            "trash recycle bin deleted files",
        ),
        (
            "system:empty-trash",
            empty_trash.as_str(),
            "trash",
            "trash recycle bin delete files",
        ),
        (
            "system:eject",
            "Eject All Disks",
            "eject",
            "unmount usb drive volume",
        ),
    ]
    .into_iter()
    .filter(|(id, ..)| *id == "system:lock" || !system_argv(id).is_empty())
    .map(|(id, title, icon, keywords)| Row {
        id: id.to_owned(),
        title: title.to_owned(),
        icon: icon.to_owned(),
        keywords: keywords.to_owned(),
        subtitle: "System".to_owned(),
        actions: vec![title.to_owned()],
        ..Row::default()
    })
    .collect()
}

fn argv(arguments: &[&str]) -> Vec<String> {
    arguments
        .iter()
        .map(|&argument| argument.to_owned())
        .collect()
}

pub(crate) fn own_helper(name: &str) -> Vec<String> {
    argv(&[OWN_PROGRAM, "--helper", name])
}

pub(crate) fn osascript(script: &str) -> Vec<String> {
    argv(&["/usr/bin/osascript", "-e", script])
}

/// The command behind `id` on this system, or nothing when there is none.
pub(crate) fn system_argv(id: &str) -> Vec<String> {
    if cfg!(target_os = "macos") {
        match id {
            "system:shutdown" => osascript(r#"tell application "System Events" to shut down"#),
            "system:restart" => osascript(r#"tell application "System Events" to restart"#),
            "system:logout" => osascript(r#"tell application "System Events" to log out"#),
            "system:sleep" => argv(&["/usr/bin/pmset", "sleepnow"]),
            "system:displays" => argv(&["/usr/bin/pmset", "displaysleepnow"]),
            "system:saver" => argv(&["/usr/bin/open", "-a", "ScreenSaverEngine"]),
            "system:appearance" => osascript(
                r#"tell application "System Events" to tell appearance preferences to set dark mode to not dark mode"#,
            ),
            "system:mute" => {
                osascript("set volume output muted (not (output muted of (get volume settings)))")
            }
            "system:volume-up" => {
                osascript("set volume output volume ((output volume of (get volume settings)) + 6)")
            }
            "system:volume-down" => {
                osascript("set volume output volume ((output volume of (get volume settings)) - 6)")
            }
            "system:trash" => {
                osascript("tell application \"Finder\"\nopen trash\nactivate\nend tell")
            }
            "system:empty-trash" => osascript(r#"tell application "Finder" to empty trash"#),
            "system:eject" => osascript(
                r#"tell application "Finder" to eject (every disk whose ejectable is true)"#,
            ),
            _ => Vec::new(),
        }
    } else if cfg!(target_os = "linux") {
        match id {
            "system:shutdown" => argv(&["systemctl", "poweroff"]),
            "system:restart" => argv(&["systemctl", "reboot"]),
            "system:logout" => argv(&[
                "sh",
                "-c",
                r#"loginctl terminate-session "${XDG_SESSION_ID:-self}""#,
            ]),
            "system:sleep" => argv(&["systemctl", "suspend"]),
            "system:lock" => argv(&["loginctl", "lock-session"]),
            "system:trash" => argv(&["gio", "open", "trash:///"]),
            "system:empty-trash" => argv(&["gio", "trash", "--empty"]),
            _ => Vec::new(),
        }
    } else if on_windows() {
        match id {
            "system:shutdown" => argv(&["shutdown.exe", "/s", "/t", "0"]),
            "system:restart" => argv(&["shutdown.exe", "/r", "/t", "0"]),
            "system:logout" => argv(&["shutdown.exe", "/l"]),
            "system:lock" => argv(&["rundll32.exe", "user32.dll,LockWorkStation"]),
            "system:sleep" | "system:displays" | "system:saver" | "system:appearance"
            | "system:mute" | "system:volume-up" | "system:volume-down" | "system:trash"
            | "system:empty-trash" | "system:eject" => own_helper(id),
            _ => Vec::new(),
        }
    } else {
        Vec::new()
    }
}

/// What to confirm before running `id`, or `""`.
pub(crate) fn system_warning(id: &str) -> String {
    match id {
        "system:shutdown" | "system:restart" => {
            "Save your work first. Open apps will be asked to quit.".to_owned()
        }
        "system:logout" => "Save your work first. Open apps will quit.".to_owned(),
        "system:empty-trash" => format!(
            "Everything in the {} will be permanently deleted.",
            trash_name()
        ),
        _ => String::new(),
    }
}

fn confirmed(title: &str, message: &str, verb: &str, destructive: bool) -> bool {
    native::confirm(
        title.as_bytes(),
        message.as_bytes(),
        verb.as_bytes(),
        flag(destructive),
    ) != 0
}

pub(crate) fn system_command(s: &mut State, row: &Row) {
    if s.system_busy {
        return;
    }
    let warning = system_warning(&row.id);
    if !warning.is_empty()
        && !confirmed(
            &format!("{}?", row.title),
            &warning,
            &row.title,
            row.id == "system:empty-trash",
        )
    {
        return;
    }
    s.hide = !row.id.starts_with("system:volume");
    if row.id == "system:lock" && cfg!(target_os = "macos") {
        if native::lock() == 0 {
            s.hide = false;
            toast(s, Tone::Failure, "Couldn’t lock the screen");
        }
        return;
    }
    s.system_title = row.title.clone();
    s.system_command = system_argv(&row.id);
    s.system_busy = true;
}

/// Finder trashes the bundle, so Put Back works and apps owned by an admin ask for a password.
pub(crate) fn uninstall_script() -> String {
    r#"on run argv
set bundle to item 1 of argv
repeat 50 times
if not (application bundle is running) then exit repeat
delay 0.2
end repeat
if application bundle is running then error "still running" number 1
set doomed to POSIX file bundle as alias
tell application "Finder" to delete doomed
end run"#
        .to_owned()
}

pub(crate) fn uninstall_app(s: &mut State, row: &Row) {
    if s.system_busy {
        return;
    }
    let title = &row.title;
    if on_windows() {
        let question = if row.id.starts_with("shell:") {
            format!("{title} and its data will be removed from this PC.")
        } else {
            format!(
                "{title} comes with its own uninstaller, which opens next. Close the app first if it’s running."
            )
        };
        if !confirmed(&format!("Uninstall {title}?"), &question, "Uninstall", true) {
            return;
        }
        s.system_command = own_helper("uninstall");
    } else if cfg!(target_os = "macos") {
        let question = format!(
            "{title} will quit if it’s open and move to the Trash. Its settings and data stay on this Mac."
        );
        if !confirmed(
            &format!("Uninstall {title}?"),
            &question,
            "Move to Trash",
            true,
        ) {
            return;
        }
        native::quit(row.id.as_bytes());
        s.system_command = osascript(&uninstall_script());
        s.system_command.push(row.id.clone());
    } else {
        return;
    }
    s.hide = true;
    s.uninstalling = row.id.clone();
    s.system_title = row.title.clone();
    s.system_busy = true;
}

/// Drops the app right away instead of waiting for the next index.
pub(crate) fn forget_app(s: &mut State, id: &str) {
    let mut catalog = s.catalog.clone();
    catalog.retain(|row| !(row.kind == Kind::App && row.id == id));
    changed_app_keys(s, &catalog);
    s.catalog = catalog;
    s.settings.favorites.retain(|favorite| favorite != id);
    s.save = true;
    refresh(s);
}

pub(crate) fn start_system(s: &mut State) -> Option<PipeChild> {
    let mut argv = std::mem::take(&mut s.system_command);
    if argv.first()? == OWN_PROGRAM {
        argv[0] = self_path()?;
    }
    let mut command = argv_command(&argv)?;
    command.stderr(Stdio::piped());
    let mut child = PipeChild::spawn(command, None).ok()?;
    if on_windows() && !s.uninstalling.is_empty() {
        child.write_all(s.uninstalling.as_bytes()).ok()?;
    }
    child.close_stdin();
    Some(child)
}

/// How a finished command went, as the arguments of [`finish_system`].
pub(crate) fn system_result(child: PipeChild) -> (bool, String) {
    let Ok(Finished { code, stderr }) = child.close() else {
        return (false, String::new());
    };
    let message = if on_windows() && code == Some(2) {
        "-128".to_owned()
    } else {
        String::from_utf8_lossy(&stderr).into_owned()
    };
    (code == Some(0), message)
}

pub(crate) fn finish_system(s: &mut State, ok: bool, message: &str) {
    s.system_busy = false;
    let uninstalled = std::mem::take(&mut s.uninstalling);
    let title = s.system_title.clone();
    if ok {
        if !uninstalled.is_empty() {
            forget_app(s, &uninstalled);
            let done = if on_windows() {
                format!("Uninstalled {title}")
            } else {
                format!("Moved {title} to the Trash")
            };
            toast(s, Tone::Success, &done);
            s.changed = true;
        }
        return;
    }
    // -128 means the password prompt or the uninstaller was cancelled.
    if message.contains("-128") {
        return;
    }
    if !uninstalled.is_empty() && message.contains("still running") {
        toast(s, Tone::Failure, &format!("{title} didn’t quit"));
        s.changed = true;
        return;
    }
    if message.contains("-1743") {
        if confirmed(
            "Allow Bloodcast to do this?",
            "Turn on System Events and Finder for Bloodcast under Privacy & Security → Automation, then try again.",
            "Open Settings",
            false,
        ) {
            open_path(
                "x-apple.systempreferences:com.apple.preference.security?Privacy_Automation",
                false,
                false,
            );
        }
        return;
    }
    let failed = if uninstalled.is_empty() {
        format!("{title} didn’t work")
    } else {
        format!("Couldn’t uninstall {title}")
    };
    toast(s, Tone::Failure, &failed);
    s.changed = true;
}
