use std::fs::{self, File, OpenOptions};
use std::io::{self, Write as _};
use std::net::Ipv6Addr;
use std::path::Path;
use std::process;

use chrono::Local;
use percent_encoding::{AsciiSet, NON_ALPHANUMERIC, percent_decode_str, utf8_percent_encode};
use serde::{Deserialize, Serialize};

use crate::app::commands::{open_path, paste};
use crate::app::native::{self, flag, path_in};
use crate::app::navigation::{navigate, refresh};
use crate::app::preferences::show_panel;
use crate::app::state::{Page, State, Window};
use crate::app::toasts::{Tone, toast};
use crate::features::assistant::{default_provider, send_question};
use crate::features::chat::{clear_chat, excerpt};
use crate::features::notes::{exists, wall_ns};
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::{lower, rank};

/// Longest text a shortcut may expand to, and the most read from the clipboard or a selection.
const MAX_TEXT_BYTES: usize = 1_048_576;

/// Everything RFC 3986 doesn't list as unreserved.
const COMPONENT: &AsciiSet = &NON_ALPHANUMERIC
    .remove(b'-')
    .remove(b'.')
    .remove(b'_')
    .remove(b'~');

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct Shortcut {
    #[serde(default)]
    pub(crate) id: String,
    pub(crate) name: String,
    #[serde(default)]
    pub(crate) keyword: String,
    pub(crate) body: String,
}

/// The three kinds of saved templates, each with its own file and editor.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub(crate) enum Library {
    #[default]
    Snippets,
    Quicklinks,
    Prompts,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct Shortcuts {
    pub(crate) snippets: Vec<Shortcut>,
    pub(crate) quicklinks: Vec<Shortcut>,
    pub(crate) prompts: Vec<Shortcut>,
    pub(crate) editing: String,
    pub(crate) library: Library,
    pub(crate) pending: String,
    pub(crate) action: String,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct Substitutions {
    pub(crate) input: String,
    pub(crate) clipboard: String,
    pub(crate) date: String,
    pub(crate) time: String,
    pub(crate) selection: String,
}

/// Fills in the placeholders once, so substituted text is never expanded again.
/// Returns an empty string when the result is too long.
pub(crate) fn expand_shortcut(item: &Shortcut, link: bool, values: &Substitutions) -> String {
    let placeholders = [
        ("{argument}", &values.input),
        ("{query}", &values.input),
        ("{date}", &values.date),
        ("{time}", &values.time),
        ("{clipboard}", &values.clipboard),
        ("{selection}", &values.selection),
    ];
    let mut out = String::new();
    let mut rest = item.body.as_str();
    while let Some(start) = rest.find('{') {
        out.push_str(&rest[..start]);
        rest = &rest[start..];
        let known = placeholders
            .iter()
            .find(|(name, _)| rest.starts_with(name) && !(link && *name == "{selection}"));
        let Some((name, value)) = known else {
            out.push('{');
            rest = &rest[1..];
            continue;
        };
        rest = &rest[name.len()..];
        if link {
            out.extend(utf8_percent_encode(value, COMPONENT));
        } else {
            out.push_str(value);
        }
        if out.len() > MAX_TEXT_BYTES {
            return String::new();
        }
    }
    out.push_str(rest);
    if out.len() > MAX_TEXT_BYTES {
        String::new()
    } else {
        out
    }
}

pub(crate) fn valid_quicklink(item: &Shortcut) -> bool {
    if item.body.contains("{clipboard}") {
        return false;
    }
    let Some((_, rest)) = item.body.split_once("://") else {
        return false;
    };
    let authority = rest.split(['/', '?', '#']).next().unwrap_or_default();
    if authority.contains(['{', '@']) {
        return false;
    }
    let sample = expand_shortcut(
        item,
        true,
        &Substitutions {
            input: "search".into(),
            date: "date".into(),
            time: "time".into(),
            ..Substitutions::default()
        },
    );
    web_query(&sample).is_some_and(|query| {
        query
            .split('&')
            .filter(|param| !param.is_empty())
            .all(harmless_param)
    })
}

/// The query of a strict HTTP or HTTPS URL, empty when it has none, or None for anything else.
/// A lenient parser would quietly repair spaces, line breaks and backslashes instead.
fn web_query(url: &str) -> Option<&str> {
    if url.contains(|c: char| c == ' ' || c == '\\' || c.is_control()) {
        return None;
    }
    let (scheme, rest) = url.split_once("://")?;
    if !scheme.eq_ignore_ascii_case("https") && !scheme.eq_ignore_ascii_case("http") {
        return None;
    }
    let (authority, tail) = rest.split_at(rest.find(['/', '?', '#']).unwrap_or(rest.len()));
    let port = if let Some(literal) = authority.strip_prefix('[') {
        let (address, port) = literal.split_once(']')?;
        address.parse::<Ipv6Addr>().ok()?;
        port
    } else {
        let (host, port) = authority.split_at(authority.find(':').unwrap_or(authority.len()));
        if !valid_host(host) {
            return None;
        }
        port
    };
    if !port.is_empty() {
        let digits = port.strip_prefix(':')?;
        let valid = digits.is_empty()
            || digits.bytes().all(|b| b.is_ascii_digit()) && digits.parse::<u16>().is_ok();
        if !valid {
            return None;
        }
    }
    let before_fragment = tail.split('#').next().unwrap_or_default();
    Some(
        before_fragment
            .split_once('?')
            .map_or("", |(_, query)| query),
    )
}

fn valid_host(host: &str) -> bool {
    let plain =
        |c: char| !c.is_ascii() || c.is_ascii_alphanumeric() || "-._~!$&'()*+,;=".contains(c);
    let decoded = percent_decode_str(host).decode_utf8();
    !host.is_empty()
        && valid_escapes(host)
        && decoded.is_ok_and(|name| name.chars().all(|c| plain(c) && !c.is_control()))
}

fn harmless_param(param: &str) -> bool {
    let (key, value) = param.split_once('=').unwrap_or((param, ""));
    let (Some(key), Some(_)) = (decode_form(key), decode_form(value)) else {
        return false;
    };
    !matches!(
        key.to_ascii_lowercase().as_str(),
        "password" | "token" | "access_token" | "api_key" | "apikey" | "secret" | "client_secret"
    )
}

fn decode_form(text: &str) -> Option<String> {
    if !valid_escapes(text) {
        return None;
    }
    let spaced = text.replace('+', " ");
    let decoded = percent_decode_str(&spaced).decode_utf8().ok()?;
    Some(decoded.into_owned())
}

/// Whether two hex digits follow every percent sign.
fn valid_escapes(text: &str) -> bool {
    text.split('%').skip(1).all(|part| {
        part.as_bytes()
            .get(..2)
            .is_some_and(|digits| digits.iter().all(u8::is_ascii_hexdigit))
    })
}

/// What stops a shortcut from being saved, or an empty string when nothing does.
pub(crate) fn shortcut_problem(item: &Shortcut, library: Library) -> String {
    let problem =
        if item.name.trim_ascii().is_empty() || item.name.len() > 160 || item.name.contains('\n') {
            "Use a short name on the first line."
        } else if item.keyword.len() > 64 || item.keyword.split_ascii_whitespace().count() > 1 {
            "Use one short keyword or leave it blank."
        } else if item.body.trim_ascii().is_empty() {
            match library {
                Library::Snippets => "Enter text below the keyword.",
                Library::Quicklinks => "Enter a URL below the keyword.",
                Library::Prompts => "Enter the prompt below the keyword.",
            }
        } else if item.body.len() > 1_000_000 {
            "Use less than 1 MB of text."
        } else if library == Library::Prompts && item.body.len() > 8000 {
            "Keep the prompt under 8,000 characters."
        } else if library == Library::Quicklinks && !valid_quicklink(item) {
            "Use an HTTP or HTTPS URL without credentials. Put {query} in the path or search terms."
        } else if item.body.contains("PRIVATE KEY-----")
            || item.body.contains("Authorization: Bearer ")
        {
            "Don’t save private keys or access tokens here."
        } else {
            ""
        };
    problem.to_owned()
}

pub(crate) fn library_of(kind: Kind) -> Library {
    match kind {
        Kind::Quicklink => Library::Quicklinks,
        Kind::Prompt => Library::Prompts,
        _ => Library::Snippets,
    }
}

/// The lowercase name used in messages.
pub(crate) fn library_noun(library: Library) -> String {
    match library {
        Library::Snippets => "snippet",
        Library::Quicklinks => "quicklink",
        Library::Prompts => "AI command",
    }
    .to_owned()
}

/// The title case name used in action labels.
pub(crate) fn library_title(library: Library) -> String {
    match library {
        Library::Snippets => "Snippet",
        Library::Quicklinks => "Quicklink",
        Library::Prompts => "AI Command",
    }
    .to_owned()
}

pub(crate) fn shortcut_path(s: &State, library: Library) -> String {
    let name = match library {
        Library::Snippets => "snippets.json",
        Library::Quicklinks => "quicklinks.json",
        Library::Prompts => "ai-commands.json",
    };
    path_in(&s.data, name)
}

pub(crate) fn id_prefix(library: Library) -> String {
    match library {
        Library::Snippets => "snippet",
        Library::Quicklinks => "quicklink",
        Library::Prompts => "prompt",
    }
    .to_owned()
}

pub(crate) fn library_items(s: &State, library: Library) -> Vec<Shortcut> {
    saved(s, library).to_vec()
}

fn saved(s: &State, library: Library) -> &[Shortcut] {
    match library {
        Library::Snippets => &s.shortcuts.snippets,
        Library::Quicklinks => &s.shortcuts.quicklinks,
        Library::Prompts => &s.shortcuts.prompts,
    }
}

pub(crate) fn store_items(s: &mut State, library: Library, items: Vec<Shortcut>) {
    match library {
        Library::Snippets => s.shortcuts.snippets = items,
        Library::Quicklinks => s.shortcuts.quicklinks = items,
        Library::Prompts => s.shortcuts.prompts = items,
    }
}

/// Reads one library. A missing file is empty, and an unreadable or invalid one is None.
pub(crate) fn load_shortcuts(path: &str, library: Library) -> Option<Vec<Shortcut>> {
    if matches!(exists(path), Ok(false)) {
        return Some(Vec::new());
    }
    let text = fs::read_to_string(path).ok()?;
    let items: Vec<Shortcut> = serde_json::from_str(&text).ok()?;
    let prefix = format!("{}-", id_prefix(library));
    items
        .iter()
        .all(|item| item.id.starts_with(&prefix) && shortcut_problem(item, library).is_empty())
        .then_some(items)
}

pub(crate) fn shortcut_row(item: &Shortcut, library: Library, paste: bool) -> Row {
    let title = library_title(library);
    let (kind, icon) = match library {
        Library::Snippets => (Kind::Snippet, "clipboard"),
        Library::Quicklinks => (Kind::Quicklink, "link"),
        Library::Prompts => (Kind::Prompt, "sparkles"),
    };
    let uses: &[&str] = match library {
        Library::Snippets if paste => &["Paste to Active App", "Copy to Clipboard"],
        Library::Snippets => &["Copy to Clipboard"],
        Library::Quicklinks => &["Open in Browser", "Copy URL"],
        Library::Prompts if item.body.contains("{selection}") => &["Run on Selection"],
        Library::Prompts => &["Ask AI"],
    };
    let mut labels: Vec<String> = uses.iter().copied().map(String::from).collect();
    labels.push(format!("Edit {title}"));
    labels.push(format!("Delete {title}…"));
    Row {
        id: item.id.clone(),
        title: item.name.clone(),
        subtitle: item.keyword.clone(),
        kind,
        icon: icon.into(),
        keywords: item.keyword.clone(),
        actions: labels,
        ..Row::default()
    }
}

fn is_shortcut(kind: Kind) -> bool {
    matches!(kind, Kind::Snippet | Kind::Quicklink | Kind::Prompt)
}

pub(crate) fn index_shortcuts(s: &mut State) {
    s.snippets_changed = true;
    s.catalog.retain(|row| !is_shortcut(row.kind));
    let paste = (s.capabilities & 16) != 0;
    for library in [Library::Snippets, Library::Quicklinks, Library::Prompts] {
        let rows: Vec<Row> = saved(s, library)
            .iter()
            .map(|item| shortcut_row(item, library, paste))
            .collect();
        s.catalog.extend(rows);
    }
}

pub(crate) fn read_shortcuts(s: &mut State) {
    for library in [Library::Snippets, Library::Quicklinks, Library::Prompts] {
        match load_shortcuts(&shortcut_path(s, library), library) {
            Some(items) => store_items(s, library, items),
            None => {
                let text = format!("Couldn’t read {}s", library_noun(library));
                toast(s, Tone::Failure, &text);
            }
        }
    }
    index_shortcuts(s);
}

pub(crate) fn shortcut_rows(s: &State) -> Vec<Row> {
    if s.page == Page::Substitute {
        return s
            .catalog
            .iter()
            .find(|row| row.id == s.shortcuts.pending && is_shortcut(row.kind))
            .map(|row| prompt_row(s, row))
            .into_iter()
            .collect();
    }
    let link = s.page == Page::Quicklinks;
    let kind = if link { Kind::Quicklink } else { Kind::Snippet };
    let rows: Vec<Row> = s
        .catalog
        .iter()
        .filter(|row| row.kind == kind)
        .cloned()
        .collect();
    let mut hits = rank(&rows, &s.query, &s.settings, false);
    let (id, title, subtitle) = if link {
        (
            "create-quicklink",
            "Create Quicklink",
            "Use {query} for search terms",
        )
    } else {
        (
            "create-snippet",
            "Create Snippet",
            "{date}, {time}, {clipboard}, {argument}",
        )
    };
    hits.push(Row {
        id: id.into(),
        title: title.into(),
        icon: "pen".into(),
        group: "Actions".into(),
        subtitle: subtitle.into(),
        ..Row::default()
    });
    hits
}

/// The only row while a shortcut waits for its argument.
fn prompt_row(s: &State, row: &Row) -> Row {
    let mut actions = vec![s.shortcuts.action.clone()];
    if !s.shortcuts.action.starts_with("Copy") && row.kind != Kind::Prompt {
        let copy = if row.kind == Kind::Quicklink {
            "Copy URL"
        } else {
            "Copy to Clipboard"
        };
        actions.push(copy.into());
    }
    Row {
        actions,
        subtitle: "Required".into(),
        ..row.clone()
    }
}

/// Saves a library unless its file changed since it was read. Returns what went wrong, if anything.
pub(crate) fn write_shortcuts(s: &mut State, library: Library, items: Vec<Shortcut>) -> String {
    let path = shortcut_path(s, library);
    let Some(before) = load_shortcuts(&path, library) else {
        return "Can’t read the existing file. Check that it’s valid and readable.".into();
    };
    if before != saved(s, library) {
        return "The file changed. Reopen the list before making changes.".into();
    }
    let written = serde_json::to_vec(&items)
        .map_err(io::Error::from)
        .and_then(|bytes| write_synced(Path::new(&path), &bytes));
    if written.is_err() {
        return "Check disk space and folder permissions.".into();
    }
    store_items(s, library, items);
    index_shortcuts(s);
    String::new()
}

/// Replaces a file so the save survives a power loss. A new file is readable only by this user,
/// and an existing one keeps its permissions.
fn write_synced(path: &Path, bytes: &[u8]) -> io::Result<()> {
    let name = path.file_name().ok_or(io::ErrorKind::InvalidInput)?;
    let temporary = path.with_file_name(format!(
        ".{}.tmp-{}-{}",
        name.to_string_lossy(),
        process::id(),
        wall_ns()
    ));
    let mut options = OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    std::os::unix::fs::OpenOptionsExt::mode(&mut options, 0o600);
    let mut file = options.open(&temporary)?;
    let replaced = fill(&mut file, path, bytes).and_then(|()| {
        drop(file);
        fs::rename(&temporary, path)
    });
    if let Err(error) = replaced {
        // The write already failed, so a leftover temporary file is the lesser problem.
        let _ = fs::remove_file(&temporary);
        return Err(error);
    }
    #[cfg(unix)]
    if let Some(folder) = path.parent().filter(|folder| *folder != Path::new("")) {
        File::open(folder)?.sync_all()?;
    }
    Ok(())
}

fn fill(file: &mut File, target: &Path, bytes: &[u8]) -> io::Result<()> {
    file.write_all(bytes)?;
    if cfg!(unix)
        && let Ok(existing) = fs::symlink_metadata(target)
        && existing.is_file()
    {
        file.set_permissions(existing.permissions())?;
    }
    file.sync_all()
}

/// Saves the editor's text as a new or existing shortcut. Returns what went wrong, if anything.
pub(crate) fn save_shortcut(s: &mut State, content: &str) -> String {
    let library = s.shortcuts.library;
    let content = content.replace("\r\n", "\n").replace('\r', "\n");
    let mut lines = content.splitn(3, '\n');
    let name = lines.next().and_then(|line| line.strip_prefix("Name:"));
    let keyword = lines.next().and_then(|line| line.strip_prefix("Keyword:"));
    let (Some(name), Some(keyword), Some(body)) = (name, keyword, lines.next()) else {
        let last = match library {
            Library::Snippets => "text",
            Library::Quicklinks => "URL",
            Library::Prompts => "prompt",
        };
        return format!("Use Name: on line one, Keyword: on line two, then your {last}.");
    };
    let mut item = Shortcut {
        id: s.shortcuts.editing.clone(),
        name: name.trim_ascii().to_owned(),
        keyword: keyword.trim_ascii().to_owned(),
        body: if library == Library::Snippets {
            body
        } else {
            body.trim_ascii()
        }
        .to_owned(),
    };
    let problem = shortcut_problem(&item, library);
    if !problem.is_empty() {
        return problem;
    }
    let key = lower(&item.keyword);
    let taken =
        |row: &Row| is_shortcut(row.kind) && row.id != item.id && lower(&row.keywords) == key;
    if !key.is_empty() && s.catalog.iter().any(taken) {
        return "That keyword is already in use. Choose another one.".into();
    }
    let mut items = library_items(s, library);
    if item.id.is_empty() {
        item.id = format!("{}-{}", id_prefix(library), wall_ns());
        while items.iter().any(|old| old.id == item.id) {
            item.id.push_str("-1");
        }
        items.push(item.clone());
    } else if let Some(old) = items.iter_mut().find(|old| old.id == item.id) {
        *old = item.clone();
    } else {
        return "This item no longer exists.".into();
    }
    let error = write_shortcuts(s, library, items);
    if !error.is_empty() {
        return error;
    }
    match library {
        Library::Snippets => navigate(s, Page::Snippets),
        Library::Quicklinks => navigate(s, Page::Quicklinks),
        Library::Prompts => {
            // AI commands have no list of their own, so show the saved one in search.
            navigate(s, Page::Home);
            s.query = item.name;
            refresh(s);
        }
    }
    if let Some(at) = s.rows.iter().position(|row| row.id == item.id) {
        s.selected = at as u64;
    }
    String::new()
}

/// Deletes a shortcut and forgets its use. Returns what went wrong, if anything.
pub(crate) fn delete_shortcut(s: &mut State, library: Library, id: &str) -> String {
    let mut items = library_items(s, library);
    let before = items.len();
    items.retain(|item| item.id != id);
    if items.len() + 1 != before {
        return "Reopen the list before deleting this item.".into();
    }
    let error = write_shortcuts(s, library, items);
    if !error.is_empty() {
        return error;
    }
    s.settings.favorites.retain(|value| value != id);
    s.settings.recent.retain(|value| value != id);
    s.save = true;
    refresh(s);
    String::new()
}

/// The editor window flag: 2 and 3 edit or create a snippet, 4 and 5 a quicklink,
/// 6 and 7 an AI command.
pub(crate) fn shortcut_flag(s: &State) -> u32 {
    let base = match s.shortcuts.library {
        Library::Snippets => 2,
        Library::Quicklinks => 4,
        Library::Prompts => 6,
    };
    base + flag(s.shortcuts.editing.is_empty())
}

pub(crate) fn edit_shortcut(s: &mut State, library: Library, item: &Shortcut) {
    s.shortcuts.editing = item.id.clone();
    s.shortcuts.library = library;
    s.window = Window::Shortcut;
    s.visible = false;
    native::show(0);
    let content = format!(
        "Name: {}\nKeyword: {}\n{}",
        item.name, item.keyword, item.body
    );
    native::editor(content.as_bytes(), shortcut_flag(s));
}

pub(crate) fn shortcut_command(s: &mut State, id: &str) {
    let library = match id {
        "quicklinks" | "create-quicklink" => Library::Quicklinks,
        "create-ai-command" => Library::Prompts,
        _ => Library::Snippets,
    };
    if id.starts_with("create-") {
        let name = if matches!(s.page, Page::Snippets | Page::Quicklinks) {
            s.query.trim_ascii()
        } else {
            ""
        };
        let body = match library {
            Library::Quicklinks => "https://",
            Library::Prompts => "{selection}",
            Library::Snippets => "",
        };
        let draft = Shortcut {
            name: name.to_owned(),
            body: body.to_owned(),
            ..Shortcut::default()
        };
        edit_shortcut(s, library, &draft);
        return;
    }
    navigate(
        s,
        if library == Library::Quicklinks {
            Page::Quicklinks
        } else {
            Page::Snippets
        },
    );
    read_shortcuts(s);
    refresh(s);
}

/// Handles the editor window: 22 saves the first `index` bytes of `text` and 23 cancels.
pub(crate) fn shortcut_event(s: &mut State, kind: u32, index: u64, text: &[u8]) {
    let content = usize::try_from(index).ok().and_then(|end| text.get(..end));
    match (kind, content) {
        (22, Some(content)) => {
            let content = String::from_utf8_lossy(content);
            let problem = save_shortcut(s, &content);
            if !problem.is_empty() {
                let title = format!("Couldn’t save {}", library_noun(s.shortcuts.library));
                native::confirm(title.as_bytes(), problem.as_bytes(), b"Return to Editor", 0);
                native::editor(content.as_bytes(), shortcut_flag(s));
                return;
            }
        }
        (23, _) => {}
        _ => return,
    }
    s.shortcuts.editing.clear();
    show_panel(s);
}

/// Text a native call copies into a buffer, or None when it's empty or doesn't fit.
fn native_text(read: fn(&mut [u8]) -> u32) -> Option<String> {
    let mut buffer = vec![0; MAX_TEXT_BYTES];
    let count = read(&mut buffer) as usize;
    let bytes = buffer.get(..count).filter(|bytes| !bytes.is_empty())?;
    Some(String::from_utf8_lossy(bytes).into_owned())
}

/// Reads clipboard text for {clipboard}, None when it's empty, too big or private.
pub(crate) fn clipboard_text() -> Option<String> {
    native_text(native::clipboard)
}

/// Reads the text selected in the app in front, None when nothing is selected or it's too big.
pub(crate) fn selected_text() -> Option<String> {
    native_text(native::selection).filter(|text| !text.trim_ascii().is_empty())
}

pub(crate) fn substitutions(input: &str, clipboard: &str) -> Substitutions {
    let now = Local::now();
    Substitutions {
        input: input.to_owned(),
        clipboard: clipboard.to_owned(),
        date: now.format("%Y-%m-%d").to_string(),
        time: now.format("%H:%M:%S").to_string(),
        ..Substitutions::default()
    }
}

/// One id and keyword per line, the format the native watcher reads.
pub(crate) fn snippet_keys(s: &State) -> String {
    let lines: Vec<String> = s
        .shortcuts
        .snippets
        .iter()
        .filter(|item| !item.keyword.is_empty())
        .map(|item| format!("{}\t{}", item.id, item.keyword))
        .collect();
    lines.join("\n")
}

pub(crate) fn takes_input(item: &Shortcut) -> bool {
    item.body.contains("{query}") || item.body.contains("{argument}")
}

pub(crate) fn find_snippet(s: &State, id: &str) -> Option<Shortcut> {
    s.shortcuts
        .snippets
        .iter()
        .find(|item| item.id == id)
        .cloned()
}

pub(crate) fn sync_snippets(s: &mut State) {
    if !s.snippets_changed {
        return;
    }
    s.snippets_changed = false;
    let on = s.settings.expand_snippets && cfg!(target_os = "macos");
    native::snippets(flag(on), snippet_keys(s).as_bytes());
}

/// A keyword was typed in another app and already erased there. The payload is the id and
/// keyword split by a tab.
pub(crate) fn expand_snippet(s: &mut State, payload: &str) {
    let Some((id, keyword)) = payload.split_once('\t') else {
        return;
    };
    // Deleted since the watcher last heard, so give the keyword back.
    let Some(item) = find_snippet(s, id) else {
        native::expand(keyword.as_bytes());
        return;
    };
    if takes_input(&item) {
        if s.window != Window::Panel {
            native::expand(keyword.as_bytes());
            let text = format!("Close Bloodcast’s other window to use {}", item.name);
            toast(s, Tone::Info, &text);
            return;
        }
        s.shortcuts.pending = item.id;
        s.shortcuts.action = "Paste to Active App".into();
        navigate(s, Page::Substitute);
        s.placeholder = format!("Enter text for {}…", item.name);
        show_panel(s);
        return;
    }
    let mut clipboard = String::new();
    if item.body.contains("{clipboard}") {
        let Some(text) = clipboard_text() else {
            native::expand(keyword.as_bytes());
            let text = format!("No clipboard text for {}", item.name);
            toast(s, Tone::Failure, &text);
            return;
        };
        clipboard = text;
    }
    let text = expand_shortcut(&item, false, &substitutions("", &clipboard));
    if text.is_empty() || native::expand(text.as_bytes()) != 1 {
        toast(s, Tone::Failure, &format!("Couldn’t expand {}", item.name));
    }
}

/// A custom AI command, with the selection and argument filled in, opens as a new chat.
pub(crate) fn run_prompt(s: &mut State, item: &Shortcut, values: &Substitutions) {
    let uses = item.body.contains("{selection}");
    let mut filled = values.clone();
    if uses {
        let Some(text) = selected_text() else {
            toast(s, Tone::Failure, "Select some text in another app first");
            return;
        };
        if text.len() > 12000 {
            toast(
                s,
                Tone::Failure,
                "Select less text, up to 12,000 characters.",
            );
            return;
        }
        filled.selection = text;
    }
    let question = expand_shortcut(item, false, &filled);
    let title = if uses {
        format!("{}\n{}", item.name, excerpt(&filled.selection, 280))
    } else {
        item.name.clone()
    };
    clear_chat(s);
    navigate(s, Page::Ask);
    // A custom prompt may explain rather than rewrite, so pasting is offered but not the default.
    s.chat_paste = if uses { 1 } else { 0 };
    let provider = default_provider(&s.settings);
    send_question(s, &provider, &title, &question);
}

pub(crate) fn run_shortcut(s: &mut State, library: Library, item: &Shortcut, label: &str) {
    let link = library == Library::Quicklinks;
    let prompt = takes_input(item);
    if prompt && (s.page != Page::Substitute || s.shortcuts.pending != item.id) {
        s.shortcuts.pending = item.id.clone();
        s.shortcuts.action = label.to_owned();
        navigate(s, Page::Substitute);
        s.placeholder = if link {
            "Enter search terms…".into()
        } else {
            format!("Enter text for {}…", item.name)
        };
        return;
    }
    if prompt && s.query.trim_ascii().is_empty() {
        toast(s, Tone::Failure, "Enter text to continue");
        return;
    }
    if library == Library::Prompts {
        let values = substitutions(&s.query, "");
        run_prompt(s, item, &values);
        return;
    }
    let mut clipboard = String::new();
    if !link && item.body.contains("{clipboard}") {
        let Some(text) = clipboard_text() else {
            toast(s, Tone::Failure, "No clipboard text available");
            return;
        };
        clipboard = text;
    }
    let text = expand_shortcut(item, link, &substitutions(&s.query, &clipboard));
    if text.is_empty() {
        toast(s, Tone::Failure, "Expanded text is too long");
        return;
    }
    match label {
        "Open in Browser" => {
            if !link || !open_path(&text, false, false) {
                toast(s, Tone::Failure, "Couldn’t open quicklink");
                return;
            }
            s.hide = true;
        }
        "Paste to Active App" => match paste(s, 0, text.as_bytes()) {
            1 => s.hide = true,
            2 => return,
            _ => {
                toast(s, Tone::Failure, "Couldn’t paste. Use Copy to Clipboard.");
                return;
            }
        },
        _ => {
            if native::copy(text.as_bytes()) != 1 {
                toast(s, Tone::Failure, "Couldn’t copy text");
                return;
            }
            s.hide = s.hotkey;
        }
    }
    if prompt {
        navigate(
            s,
            if link {
                Page::Quicklinks
            } else {
                Page::Snippets
            },
        );
    }
    if !s.hide {
        s.status = "Copied".into();
    }
}

pub(crate) fn shortcut_action(s: &mut State, row: &Row, label: &str) {
    let library = library_of(row.kind);
    let title = library_title(library);
    if label == format!("Delete {title}…") {
        let question = format!("Delete this {}?", library_noun(library));
        let message = format!("“{}” will be permanently deleted.", row.title);
        if native::confirm(question.as_bytes(), message.as_bytes(), b"Delete", 1) == 0 {
            return;
        }
        let error = delete_shortcut(s, library, &row.id);
        if !error.is_empty() {
            toast(s, Tone::Failure, &error);
        }
        return;
    }
    let chosen = saved(s, library)
        .iter()
        .find(|item| item.id == row.id)
        .cloned();
    match chosen {
        Some(item) if label == format!("Edit {title}") => edit_shortcut(s, library, &item),
        Some(item) => run_shortcut(s, library, &item, label),
        None => toast(s, Tone::Failure, "This item no longer exists"),
    }
}
