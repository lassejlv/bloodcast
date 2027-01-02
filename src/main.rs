//! Cuebar, a keyboard launcher.

#![cfg_attr(all(windows, not(test)), windows_subsystem = "windows")]

mod app {
    pub(crate) mod actions;
    pub(crate) mod bindings;
    pub(crate) mod commands;
    pub(crate) mod events;
    pub(crate) mod filters;
    pub(crate) mod jobs;
    pub(crate) mod r#loop;
    pub(crate) mod native;
    pub(crate) mod navigation;
    pub(crate) mod preferences;
    pub(crate) mod renamed;
    pub(crate) mod state;
    pub(crate) mod text;
    pub(crate) mod toasts;
    pub(crate) mod view;
}

mod extensions {
    pub(crate) mod background;
    pub(crate) mod commands;
    pub(crate) mod discovery;
    pub(crate) mod host;
    pub(crate) mod manage;
    pub(crate) mod protocol;
    pub(crate) mod store;
}

mod features {
    pub(crate) mod ai {
        pub(crate) mod assistant;
        pub(crate) mod chat;
        pub(crate) mod cli_assistant;
        pub(crate) mod cli_models;
    }
    pub(crate) mod answers {
        pub(crate) mod calculator;
        pub(crate) mod conversions;
        pub(crate) mod dates;
        pub(crate) mod questions;
        pub(crate) mod units;
    }
    pub(crate) mod desktop {
        pub(crate) mod switcher;
        pub(crate) mod system;
        pub(crate) mod windows;
    }
    pub(crate) mod emoji {
        pub(crate) mod picker;
        pub(crate) mod search;
        pub(crate) mod settings;
    }
    pub(crate) mod intents;
    pub(crate) mod saved {
        pub(crate) mod clipboard;
        pub(crate) mod history;
        pub(crate) mod notes;
        pub(crate) mod shortcuts;
    }
}

mod search {
    pub(crate) mod applications;
    pub(crate) mod catalog;
    pub(crate) mod files;
    pub(crate) mod folders;
    // Kept as upstream formats it, so the two can be compared.
    #[rustfmt::skip]
    mod fsearch;
    pub(crate) mod index;
    pub(crate) mod matching;
    pub(crate) mod ranking;
}

#[cfg(test)]
#[path = "../tests/assistant_tests.rs"]
mod assistant_tests;
#[cfg(test)]
#[path = "../tests/background_tests.rs"]
mod background_tests;
#[cfg(test)]
#[path = "../tests/calculator_tests.rs"]
mod calculator_tests;
#[cfg(test)]
#[path = "../tests/catalog_tests.rs"]
mod catalog_tests;
#[cfg(test)]
#[path = "../tests/commands_tests.rs"]
mod commands_tests;
#[cfg(test)]
#[path = "../tests/conversions_tests.rs"]
mod conversions_tests;
#[cfg(test)]
#[path = "../tests/emoji_tests.rs"]
mod emoji_tests;
#[cfg(test)]
#[path = "../tests/features_tests.rs"]
mod features_tests;
#[cfg(test)]
#[path = "../tests/files_tests.rs"]
mod files_tests;
#[cfg(test)]
#[path = "../tests/index_tests.rs"]
mod index_tests;
#[cfg(test)]
#[path = "../tests/library_tests.rs"]
mod library_tests;
#[cfg(test)]
#[path = "../tests/loading_tests.rs"]
mod loading_tests;
#[cfg(test)]
#[path = "../tests/matching_tests.rs"]
mod matching_tests;
#[cfg(test)]
#[path = "../tests/questions_tests.rs"]
mod questions_tests;
#[cfg(test)]
#[path = "../tests/renamed_tests.rs"]
mod renamed_tests;
#[cfg(test)]
#[path = "../tests/search_bench.rs"]
mod search_bench;
#[cfg(test)]
#[path = "../tests/shortcuts_tests.rs"]
mod shortcuts_tests;
#[cfg(test)]
#[path = "../tests/state_tests.rs"]
mod state_tests;
#[cfg(test)]
#[path = "../tests/store_tests.rs"]
mod store_tests;
#[cfg(test)]
#[path = "../tests/toasts_tests.rs"]
mod toasts_tests;

use std::io::{self, Read, Write};
use std::process::ExitCode;
use std::{env, fs};

use crate::app::bindings::restore_keys;
use crate::app::commands::index_updates;
use crate::app::jobs::self_folder;
use crate::app::r#loop::event_loop;
use crate::app::native::{self, path_in};
use crate::app::navigation::refresh;
use crate::app::preferences::{place_menu_bar, register_launch_key};
use crate::app::renamed::{adopt_environment, data_folder};
use crate::app::state::State;
use crate::app::toasts::{Tone, toast};
use crate::extensions::discovery::discover;
use crate::features::answers::conversions::load_rates;
use crate::features::saved::shortcuts::read_shortcuts;
use crate::search::applications::{applications, installed_apps};
use crate::search::catalog::Settings;
use crate::search::files::file_worker;

/// The most a helper reads from stdin.
const HELPER_INPUT: u64 = 8_388_608;
/// The most a helper writes to stdout.
const HELPER_OUTPUT: usize = 1_048_576;

/// Runs the mode the arguments name and returns the exit code.
fn run() -> u8 {
    let home = env::var("HOME")
        .or_else(|_| env::var("USERPROFILE"))
        .unwrap_or_default();
    if home.is_empty() {
        return 1;
    }
    let args: Vec<String> = env::args_os()
        .skip(1)
        .map(|argument| argument.to_string_lossy().into_owned())
        .collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    match args[..] {
        [] => launcher(home),
        ["--search-worker"] => file_worker(&home),
        ["--index-apps"] => match serde_json::to_vec(&installed_apps(&home)) {
            Ok(apps) if write_out(&apps).is_ok() => 0,
            _ => 1,
        },
        ["--helper", name] => helper_worker(name),
        // The browser starts this with the answer to a sign-in, and it goes to the copy that waits
        // for it.
        ["--answer", url] => pass_answer(url),
        _ => match io::stderr().write_all(b"Usage: cuebar\n") {
            Ok(()) => 2,
            Err(_) => 1,
        },
    }
}

/// Opens the launcher and runs it until it quits.
fn launcher(home: String) -> u8 {
    // SAFETY: the launcher starts its threads later.
    unsafe { adopt_environment() };
    let Some(folder) = self_folder() else {
        return 1;
    };
    let mut assets = env::var("CUEBAR_ASSETS").unwrap_or(folder);
    if assets.ends_with(".app/Contents/MacOS") {
        assets.push_str("/../Resources");
    }
    // On Windows this ends here when a copy already runs, before its data could move.
    let flags = native::open();
    if flags == 0 {
        // The exit code says the same if stderr is closed.
        let _ = io::stderr().write_all("Cuebar couldn’t open a native window.\n".as_bytes());
        return 2;
    }
    let data = env::var("CUEBAR_HOME").unwrap_or_else(|_| data_folder(&home));
    if fs::create_dir_all(path_in(&data, "extensions")).is_err() {
        native::close();
        return 1;
    }
    let settings: Settings = fs::read_to_string(path_in(&data, "settings.json"))
        .ok()
        .and_then(|saved| serde_json::from_str(&saved).ok())
        .unwrap_or_default();
    let mut s = State {
        bridge: fs::symlink_metadata(path_in(&assets, "bridge/store")).is_ok(),
        catalog: applications(&home),
        home,
        data,
        assets,
        settings,
        ..State::default()
    };
    discover(&mut s);
    s.capabilities = flags;
    register_launch_key(&mut s);
    place_menu_bar(&s);
    index_updates(&mut s);
    s.rates = load_rates(&s.data);
    read_shortcuts(&mut s);
    refresh(&mut s);
    restore_keys(&mut s);
    if s.capabilities & 8 != 0 {
        toast(&mut s, Tone::Info, "Shortcut: Ctrl + Alt + Space");
    }
    if !s.hotkey {
        toast(&mut s, Tone::Info, "No global shortcut");
    }
    event_loop(&mut s);
    native::close();
    0
}

/// Runs one native helper on stdin. Its status becomes the exit code.
fn helper_worker(name: &str) -> u8 {
    let mut input = Vec::new();
    let read = io::stdin()
        .lock()
        .take(HELPER_INPUT + 1)
        .read_to_end(&mut input);
    if read.is_err() || input.len() as u64 > HELPER_INPUT {
        return 1;
    }
    let mut output = vec![0; HELPER_OUTPUT];
    let result = native::helper(name.as_bytes(), &input, &mut output);
    let Some(written) = output.get(..(result >> 8) as usize) else {
        return 1;
    };
    if write_out(written).is_err() {
        return 1;
    }
    status(result)
}

fn pass_answer(url: &str) -> u8 {
    status(native::helper(b"answer", url.as_bytes(), &mut [0]))
}

/// The status in the low byte of what a native helper returns.
fn status(result: u32) -> u8 {
    result.to_le_bytes()[0]
}

fn write_out(bytes: &[u8]) -> io::Result<()> {
    let mut stdout = io::stdout().lock();
    stdout.write_all(bytes)?;
    stdout.flush()
}

fn main() -> ExitCode {
    ExitCode::from(run())
}
