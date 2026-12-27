use std::io::{self, ErrorKind, Read, Write};
use std::path::{self, Component, Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::mpsc;
use std::time::{Duration, Instant};
use std::{env, fs, thread};

use serde::{Deserialize, Serialize};

use crate::app::jobs::{PipeChild, now_ns};
use crate::app::native::{path_in, system_path};
use crate::app::navigation::refresh;
use crate::app::state::State;
use crate::search::catalog::{Kind, Row};
use crate::search::folders::list_folder;
use crate::search::ranking::{insert_top_k, lower, score};

/// How long typing rests before the subfolders are searched.
const SEARCH_DELAY_NS: u64 = 60_000_000;
const SEARCH_TIMEOUT: Duration = Duration::from_secs(4);
/// The walk and Spotlight both end well before `SEARCH_TIMEOUT` stops the worker.
const WALK_TIME: Duration = Duration::from_millis(1800);
const SPOTLIGHT_TIME: Duration = Duration::from_millis(2500);
const MAX_OUTPUT: usize = 2_000_000;
const MAX_REQUEST: u64 = 16384;
const MAX_QUERY: usize = 256;
const MAX_HITS: usize = 100;
const MAX_ROWS: usize = 200;

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub(crate) struct SearchRequest {
    pub(crate) dir: String,
    pub(crate) query: String,
    pub(crate) filter: u64,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub(crate) struct FileHit {
    pub(crate) path: String,
    pub(crate) folder: bool,
    pub(crate) score: u64,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub(crate) struct Matches {
    pub(crate) hits: Vec<FileHit>,
    pub(crate) partial: bool,
}

impl Matches {
    fn unfinished() -> Self {
        Self {
            hits: Vec::new(),
            partial: true,
        }
    }
}

#[derive(Debug, Clone, Default)]
pub(crate) struct FolderVisit {
    pub(crate) dir: String,
    pub(crate) query: String,
    pub(crate) filter: u64,
    pub(crate) selected: String,
}

pub(crate) fn hidden_folder(name: &str) -> bool {
    name.starts_with('.')
        || name.ends_with(".app")
        || name.ends_with(".photoslibrary")
        || matches!(
            name,
            "node_modules"
                | "__pycache__"
                | "target"
                | "DerivedData"
                | "AppData"
                | "Library"
                | "Caches"
                | "vendor"
        )
}

pub(crate) fn wanted(folder: bool, filter: u64) -> bool {
    filter == 0 || (folder && filter == 2) || (!folder && filter == 1)
}

pub(crate) fn consider(matches: &mut Matches, path: String, folder: bool, points: u64) {
    let hit = FileHit {
        path,
        folder,
        score: points,
    };
    insert_top_k(&mut matches.hits, hit, MAX_HITS, |a, b| {
        if a.score == b.score {
            a.path.len() < b.path.len()
        } else {
            a.score > b.score
        }
    });
}

pub(crate) fn walk_files(request: &SearchRequest) -> Matches {
    let mut result = Matches::default();
    let mut queue = vec![request.dir.clone()];
    let mut offset = 0;
    let mut seen = 0;
    let started = Instant::now();
    while offset < queue.len() {
        if queue.len() > 30_000 || seen >= 150_000 || started.elapsed() >= WALK_TIME {
            result.partial = true;
            break;
        }
        let dir = std::mem::take(&mut queue[offset]);
        offset += 1;
        let Ok(entries) = list_folder(&dir) else {
            continue;
        };
        for entry in entries {
            if entry.hidden || entry.name.starts_with('.') {
                continue;
            }
            let folder = entry.kind.is_dir();
            if !folder && !entry.kind.is_file() || folder && hidden_folder(&entry.name) {
                continue;
            }
            seen += 1;
            let points = if wanted(folder, request.filter) {
                score(&entry.name, &request.query)
            } else {
                0
            };
            if !folder && points == 0 {
                continue;
            }
            let path = path_in(&dir, &entry.name);
            if folder {
                queue.push(path.clone());
            }
            if points > 0 {
                consider(&mut result, path, folder, points);
            }
        }
    }
    result
}

pub(crate) fn spotlight(request: &SearchRequest) -> Matches {
    let mut command = Command::new("/usr/bin/mdfind");
    command.args(["-0", "-onlyin", &request.dir, "-name", &request.query]);
    let Ok((output, complete)) = capture(&mut command, MAX_OUTPUT, SPOTLIGHT_TIME) else {
        return Matches::unfinished();
    };
    let mut matches = Matches {
        partial: !complete,
        ..Matches::default()
    };
    let output = String::from_utf8_lossy(&output);
    let prefix = format!("{}/", request.dir);
    let mut examined = 0;
    for path in output.split('\0') {
        let Some(relative) = path.strip_prefix(&prefix) else {
            continue;
        };
        if relative.split('/').any(hidden_folder) {
            continue;
        }
        if examined >= 1000 {
            matches.partial = true;
            break;
        }
        examined += 1;
        let Some(name) = file_name(path) else {
            continue;
        };
        let points = score(name, &request.query);
        if points == 0 {
            continue;
        }
        let Ok(info) = fs::symlink_metadata(path) else {
            continue;
        };
        let folder = info.is_dir();
        if !folder && !info.is_file() || !wanted(folder, request.filter) {
            continue;
        }
        consider(&mut matches, path.to_owned(), folder, points);
    }
    matches
}

/// Runs `command` and returns what it printed, and whether that is everything:
/// it ended well, within `time`, and printed at most `limit` bytes.
fn capture(command: &mut Command, limit: usize, time: Duration) -> io::Result<(Vec<u8>, bool)> {
    let mut child = command
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .spawn()?;
    let stdout = child.stdout.take();
    let (sender, receiver) = mpsc::channel();
    thread::spawn(move || {
        let mut output = Vec::new();
        if let Some(stdout) = stdout {
            // A failed read ends the output early, like the end of the pipe.
            let _ = stdout.take(limit as u64 + 1).read_to_end(&mut output);
        }
        // The receiver is only gone when nobody needs the output anymore.
        let _ = sender.send(output);
    });
    let (mut output, in_time) = match receiver.recv_timeout(time) {
        Ok(output) => (output, true),
        Err(_) => {
            child.kill()?;
            (receiver.recv().unwrap_or_default(), false)
        }
    };
    let fits = output.len() <= limit;
    if !fits {
        output.truncate(limit);
        child.kill()?;
    }
    let ended = child.wait()?.success();
    Ok((output, in_time && fits && ended))
}

/// The search process: a request on stdin, its matches on stdout, both as JSON.
pub(crate) fn file_worker(home: &str) -> u8 {
    let mut bytes = Vec::new();
    let read = io::stdin()
        .lock()
        .take(MAX_REQUEST + 1)
        .read_to_end(&mut bytes);
    if read.is_err() || bytes.len() as u64 > MAX_REQUEST {
        return 2;
    }
    let Ok(request) = serde_json::from_slice::<SearchRequest>(&bytes) else {
        return 2;
    };
    let (Ok(root), Ok(scope)) = (resolve(Path::new(home)), resolve(Path::new(&request.dir))) else {
        return 2;
    };
    if !scope.starts_with(&root) || request.query.is_empty() || request.query.len() > MAX_QUERY {
        return 2;
    }
    let result = if cfg!(target_os = "macos") && root == scope {
        spotlight(&request)
    } else {
        walk_files(&request)
    };
    let mut stdout = io::stdout().lock();
    let written = serde_json::to_writer(&mut stdout, &result)
        .map_err(io::Error::from)
        .and_then(|()| stdout.flush());
    u8::from(written.is_err())
}

/// Follows links like `fs::canonicalize`, but keeps trailing parts that don't exist.
fn resolve(path: &Path) -> io::Result<PathBuf> {
    match fs::canonicalize(path) {
        Err(error) if error.kind() == ErrorKind::NotFound => {
            let full = path::absolute(path)?;
            // Without a name there is nothing to keep, and a dangling link could lead anywhere.
            let (Some(parent), Some(name)) = (full.parent(), full.file_name()) else {
                return Err(error);
            };
            if fs::symlink_metadata(&full).is_ok() {
                return Err(error);
            }
            Ok(resolve(parent)?.join(name))
        }
        resolved => resolved,
    }
}

/// The way from the folder `base` to `path`, `.` when they are the same.
fn relative(base: &str, path: &str) -> String {
    let base: Vec<Component> = Path::new(base).components().collect();
    let path: Vec<Component> = Path::new(path).components().collect();
    let shared = base.iter().zip(&path).take_while(|(a, b)| a == b).count();
    let parts: Vec<_> = base[shared..]
        .iter()
        .map(|_| "..".into())
        .chain(
            path[shared..]
                .iter()
                .map(|p| p.as_os_str().to_string_lossy()),
        )
        .collect();
    if parts.is_empty() {
        ".".into()
    } else {
        parts.join("/")
    }
}

fn file_name(path: &str) -> Option<&str> {
    Path::new(path).file_name()?.to_str()
}

pub(crate) fn file_rows(s: &State) -> Vec<Row> {
    let query = lower(s.query.trim_ascii());
    let listed = s
        .files
        .iter()
        .filter(|file| wanted(file.kind == Kind::Folder, s.filter));
    if query.is_empty() {
        return listed.take(MAX_ROWS).cloned().collect();
    }
    // Rank scores before copying the displayed rows.
    let mut best: Vec<(u64, &Row)> = Vec::with_capacity(MAX_ROWS);
    for file in listed {
        let points = score(&file.title, &query);
        if points > 0 {
            insert_top_k(&mut best, (points, file), MAX_ROWS, |a, b| a.0 > b.0);
        }
    }
    let mut hits = Vec::with_capacity(best.len() + s.found.len());
    hits.extend(best.into_iter().map(|(points, file)| Row {
        priority: points,
        group: "This Folder".into(),
        ..file.clone()
    }));
    for item in &s.found {
        let parent = Path::new(&item.path)
            .parent()
            .and_then(Path::to_str)
            .unwrap_or_default();
        if parent == s.dir || !wanted(item.folder, s.filter) {
            continue;
        }
        let location = system_path(&relative(&s.dir, parent));
        let short = if location.len() <= 40 {
            location
        } else {
            format!("…/{}", file_name(parent).unwrap_or_default())
        };
        let (kind, icon) = if item.folder {
            (Kind::Folder, "folder")
        } else {
            (Kind::File, "file-text")
        };
        hits.push(Row {
            id: item.path.clone(),
            title: file_name(&item.path).unwrap_or(&item.path).to_owned(),
            subtitle: short,
            group: "In Subfolders".into(),
            kind,
            icon: icon.into(),
            ..Row::default()
        });
    }
    hits
}

pub(crate) fn schedule_search(s: &mut State) {
    s.file_revision += 1;
    s.found.clear();
    s.file_due = 0;
    s.status.clear();
    let q = s.query.trim_ascii();
    if q.chars().count() >= 2 && q.len() <= MAX_QUERY {
        s.file_due = now_ns() + SEARCH_DELAY_NS;
        s.status = "Searching subfolders…".into();
    }
    refresh(s);
}

pub(crate) fn start_search(s: &State) -> Option<PipeChild> {
    let request = SearchRequest {
        dir: s.dir.clone(),
        query: lower(s.query.trim_ascii()),
        filter: s.filter,
    };
    let request = serde_json::to_vec(&request).ok()?;
    let mut command = Command::new(env::current_exe().ok()?);
    command.arg("--search-worker").stderr(Stdio::null());
    let mut child = PipeChild::spawn(command, Some(SEARCH_TIMEOUT)).ok()?;
    child.write_all(&request).ok()?;
    child.close_stdin();
    Some(child)
}

pub(crate) fn finish_search(s: &mut State, matches: &Matches) {
    let restored = std::mem::take(&mut s.restore_file);
    let selected = if restored.is_empty() {
        s.rows
            .get(s.selected as usize)
            .map(|row| row.id.clone())
            .unwrap_or_default()
    } else {
        restored
    };
    s.found.clone_from(&matches.hits);
    s.rows = file_rows(s);
    s.selected = s
        .rows
        .iter()
        .position(|row| row.id == selected)
        .unwrap_or_default() as u64;
    s.status = if matches.partial {
        "Partial results · Narrow the search"
    } else if s.rows.is_empty() {
        "No matching files"
    } else {
        ""
    }
    .into();
    s.changed = true;
}

/// Reads what the search process has printed so far. False once it's finished or failed.
pub(crate) fn poll_search(s: &mut State, child: &mut PipeChild, buffer: &mut Vec<u8>) -> bool {
    for _ in 0..16 {
        match child.read_available(buffer) {
            Ok(0) => {
                let result =
                    serde_json::from_slice(buffer).unwrap_or_else(|_| Matches::unfinished());
                finish_search(s, &result);
                return false;
            }
            Ok(_) if buffer.len() <= MAX_OUTPUT => {}
            Err(error) if error.kind() == ErrorKind::WouldBlock => return true,
            Ok(_) | Err(_) => {
                finish_search(s, &Matches::unfinished());
                return false;
            }
        }
    }
    true
}
