//! Finds the Codex and Claude command line tools and builds their Ask AI jobs.

use std::fs;
use std::path::Path;

use crate::app::jobs::Job;
use crate::app::native::{on_windows, path_in};
use crate::app::state::State;
use crate::features::ai::cli_models::{Env, cli_effort, cli_model, effort_index, system_env};

const CODEX_OPTIONS: [&str; 18] = [
    "exec",
    "--ephemeral",
    "--skip-git-repo-check",
    "--sandbox",
    "read-only",
    "--ignore-user-config",
    "--no-read-memories",
    "--no-subagents",
    "--web-search",
    "disabled",
    "--disable",
    "shell_tool",
    "--disable",
    "apps",
    "--disable",
    "hooks",
    "--color",
    "never",
];

const CLAUDE_OPTIONS: [&str; 11] = [
    "--print",
    "--output-format",
    "text",
    "--safe-mode",
    "--no-session-persistence",
    "--tools",
    "",
    "--strict-mcp-config",
    "--disable-slash-commands",
    "--permission-mode",
    "dontAsk",
];

/// GUI apps often start with a system-only PATH. Also cover standalone, Bun, npm and Homebrew
/// installs without running a login shell.
pub(crate) fn cli_dirs(home: &str) -> Vec<String> {
    vec![
        format!("{home}/.local/bin"),
        format!("{home}/.bun/bin"),
        format!("{home}/.npm-global/bin"),
        format!("{home}/.volta/bin"),
        format!("{home}/.local/share/vite-plus/bin"),
        "/opt/homebrew/bin".to_owned(),
        "/usr/local/bin".to_owned(),
        "/usr/bin".to_owned(),
        "/bin".to_owned(),
    ]
}

/// npm and other installers add .cmd files on Windows, which only the command prompt can start.
pub(crate) fn windows_cli(home: &str, name: &str) -> Option<String> {
    let path = system_env("PATH").unwrap_or_default();
    let mut dirs: Vec<String> = path.split(';').map(str::to_owned).collect();
    for dir in [".local\\bin", ".bun\\bin", ".volta\\bin", "scoop\\shims"] {
        dirs.push(path_in(home, dir));
    }
    if let Some(base) = system_env("APPDATA") {
        dirs.push(path_in(&base, "npm"));
    }
    if let Some(base) = system_env("LOCALAPPDATA") {
        for dir in ["pnpm", "Volta\\bin", "Microsoft\\WinGet\\Links"] {
            dirs.push(path_in(&base, dir));
        }
    }
    dirs.retain(|dir| Path::new(dir).is_absolute());
    [".exe", ".cmd"].iter().find_map(|suffix| {
        dirs.iter()
            .map(|dir| path_in(dir, &format!("{name}{suffix}")))
            .find(|path| fs::symlink_metadata(path).is_ok())
    })
}

/// The command prompt gives these characters a meaning of its own.
pub(crate) fn plain_argument(text: &str) -> bool {
    !text.contains([
        '&', '|', '<', '>', '^', '%', '!', '"', '(', ')', '\'', '`', ';', ',', '=',
    ])
}

#[cfg(unix)]
fn is_executable(path: &str) -> bool {
    use std::os::unix::fs::PermissionsExt;
    fs::metadata(path).is_ok_and(|meta| meta.is_file() && meta.permissions().mode() & 0o111 != 0)
}

#[cfg(not(unix))]
fn is_executable(path: &str) -> bool {
    fs::metadata(path).is_ok_and(|meta| meta.is_file())
}

pub(crate) fn cli_path(home: &str, provider: &str) -> Option<String> {
    let variable = match provider {
        "codex" => "BLOODCAST_CODEX_PATH",
        "claude" => "BLOODCAST_CLAUDE_PATH",
        _ => return None,
    };
    if let Some(path) = system_env(variable).filter(|path| !path.is_empty()) {
        if !Path::new(&path).is_absolute() {
            return None;
        }
        let found = if on_windows() {
            fs::symlink_metadata(&path).is_ok()
        } else {
            is_executable(&path)
        };
        return found.then_some(path);
    }
    if on_windows() {
        return windows_cli(home, provider);
    }
    let search = system_env("PATH").unwrap_or_default();
    let on_path = search
        .split(':')
        .filter(|dir| Path::new(dir).is_absolute())
        .map(str::to_owned);
    on_path
        .chain(cli_dirs(home))
        .map(|dir| path_in(&dir, provider))
        .find(|path| is_executable(path))
}

pub(crate) fn cli_job(s: &State, provider: &str, path: &str, question: &str, env: Env) -> Job {
    let mut argv: Vec<String> = Vec::new();
    let script = on_windows() && !path.to_lowercase().ends_with(".exe");
    if script {
        argv.extend(["cmd.exe", "/d", "/c", "call"].map(String::from));
    }
    if !on_windows() {
        // npm shims use /usr/bin/env node. Pass PATH to the child only.
        let search = env("PATH").unwrap_or_default();
        let mut dirs: Vec<String> = search
            .split(':')
            .filter(|dir| Path::new(dir).is_absolute())
            .map(str::to_owned)
            .collect();
        dirs.extend(cli_dirs(&s.home));
        argv.push("/usr/bin/env".to_owned());
        argv.push(format!("PATH={}", dirs.join(":")));
    }
    argv.push(path.to_owned());
    let options: &[&str] = if provider == "codex" {
        &CODEX_OPTIONS
    } else {
        &CLAUDE_OPTIONS
    };
    argv.extend(options.iter().copied().map(String::from));
    let model = cli_model(&s.settings, provider, env);
    if !model.is_empty() && (!script || plain_argument(&model)) {
        argv.push("--model".to_owned());
        argv.push(model);
    }
    let effort = cli_effort(&s.settings, provider);
    let seconds = if effort_index(&effort) >= 3 { 600 } else { 120 };
    if !effort.is_empty() {
        argv.push("--effort".to_owned());
        argv.push(effort);
    }
    if provider == "codex" {
        argv.push("-".to_owned());
    }
    let prompt = format!(
        "Reply to the following directly in plain text. Do not use tools, inspect files or perform actions.\n\n{question}"
    );
    Job {
        kind: "ask".to_owned(),
        note: provider.to_owned(),
        argv,
        cwd: path_in(&s.data, "ask"),
        input: prompt.into_bytes(),
        seq: s.ask_id,
        seconds,
    }
}
