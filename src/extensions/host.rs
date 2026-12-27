//! The bridge process that runs extensions.

use std::io::ErrorKind;
use std::process::Stdio;
use std::{env, fs};

use crate::app::jobs::{Job, PipeChild, argv_command, helper_path, request_job};
use crate::app::native::{on_windows, path_in};
use crate::app::state::State;
use crate::app::toasts::{Tone, toast};
use crate::extensions::protocol::receive;

/// The most output kept while waiting for the end of a line.
const LONGEST_REPLY: usize = 40_000_000;

/// Sends the waiting requests and handles the replies that are ready, one JSON object per line.
/// Returns whether the bridge still works.
pub(crate) fn pump(s: &mut State, child: &mut PipeChild, buffer: &mut Vec<u8>) -> bool {
    for request in &s.outbox {
        if child.write_all(format!("{request}\n").as_bytes()).is_err() {
            return false;
        }
    }
    s.outbox.clear();
    for _ in 0..16 {
        let before = buffer.len();
        match child.read_available(buffer) {
            Ok(0) => return false,
            Ok(_) if buffer.len() > LONGEST_REPLY => return false,
            Ok(_) => {}
            Err(error) => return error.kind() == ErrorKind::WouldBlock,
        }
        let mut start = 0;
        for end in before..buffer.len() {
            if buffer[end] != b'\n' {
                continue;
            }
            let Ok(line) = str::from_utf8(&buffer[start..end]) else {
                return false;
            };
            receive(s, line);
            start = end + 1;
        }
        buffer.drain(..start);
    }
    true
}

/// The command that runs extensions, or nothing when it still has to be downloaded.
pub(crate) fn bridge_command(s: &State) -> Vec<String> {
    if let Ok(path) = env::var("BLOODCAST_BRIDGE") {
        return vec![path];
    }
    let built = helper_path(if on_windows() { "Bridge.exe" } else { "Bridge" });
    if !built.is_empty() {
        return vec![built];
    }
    if !cfg!(target_os = "macos") {
        // The installer of Bun changes PATH only for programs that start later.
        let own = path_in(&s.home, r".bun\bin\bun.exe");
        let bun = if on_windows() && fs::symlink_metadata(&own).is_ok() {
            own
        } else {
            "bun".to_owned()
        };
        return vec![bun, path_in(&s.assets, "bridge/bridge.cjs")];
    }
    let download =
        fs::read_to_string(path_in(&s.assets, "bridge/download.txt")).unwrap_or_default();
    let lines: Vec<&str> = download.trim_ascii().split('\n').collect();
    let [_, version] = lines[..] else {
        return Vec::new();
    };
    let path = path_in(&s.data, &format!("runtime/{version}/Bridge"));
    if fs::symlink_metadata(&path).is_ok() {
        vec![path]
    } else {
        Vec::new()
    }
}

pub(crate) fn fetch_runtime(s: &mut State) {
    s.fetching = true;
    toast(s, Tone::Working, "Downloading support files…");
    s.changed = true;
    let job = Job {
        kind: "runtime".to_owned(),
        argv: vec![
            "/bin/sh".to_owned(),
            path_in(&s.assets, "bridge/runtime.sh"),
            path_in(&s.data, "runtime"),
        ],
        seconds: 900,
        ..Job::default()
    };
    request_job(s, job);
}

pub(crate) fn with_folders(s: &State, mut argv: Vec<String>) -> Vec<String> {
    argv.extend([
        path_in(&s.data, "extensions"),
        path_in(&s.data, "storage"),
        path_in(&s.assets, "bridge/store"),
    ]);
    argv
}

pub(crate) fn start_bridge(s: &mut State, argv: Vec<String>) -> Option<PipeChild> {
    if argv.is_empty() {
        return None;
    }
    let mut command = argv_command(&with_folders(s, argv))?;
    command.stderr(Stdio::inherit());
    let child = PipeChild::spawn(command, None).ok()?;
    s.bridge = true;
    Some(child)
}
