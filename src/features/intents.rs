use percent_encoding::{AsciiSet, NON_ALPHANUMERIC, utf8_percent_encode};

use crate::app::actions::action_title;
use crate::app::jobs::{Job, helper_path};
use crate::app::native::path_in;
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::features::ai::assistant::{ask_action, default_provider, provider_name};
use crate::features::ai::chat::expire_chat;
use crate::features::answers::dates::among;
use crate::features::answers::questions::{after, answer};
use crate::features::desktop::windows::window_rows;
use crate::search::catalog::{Kind, Row, Settings};
use crate::search::matching::Matcher;
use crate::search::ranking::{lower, rank};

/// Everything but the characters RFC 3986 never reserves.
const URL_COMPONENT: &AsciiSet = &NON_ALPHANUMERIC
    .remove(b'-')
    .remove(b'.')
    .remove(b'_')
    .remove(b'~');

const FILLERS: &str = "can could would will you please i i'd i'm like want need to my the a an this that it it's its me is are be for just now so very all some let lets let's hey ok on mac macbook imac computer pc laptop machine system min mit den det kan du gerne vil jeg har have computeren maskinen";

#[derive(Debug, Clone, Default)]
pub(crate) struct Reading {
    pub(crate) query: String,
    pub(crate) kind: String,
    pub(crate) value: String,
}

pub(crate) fn spoken_command(id: &str) -> &'static str {
    match id {
        "system:shutdown" => {
            "shut down|shutdown|shut off|turn off|power off|power down|switch off|sluk"
        }
        "system:restart" => "restart|reboot|start again|genstart",
        "system:logout" => "log out|log me out|logout|sign out|sign me out|log ud",
        "system:sleep" => "sleep|go to sleep|put to sleep|suspend|sov|dvale",
        "system:lock" => "lock|lock screen|lock up|lås|lås skærmen",
        "system:displays" => {
            "turn off screen|turn off display|turn off displays|turn off monitor|switch off screen|screen off|sleep screen|sluk skærmen"
        }
        "system:saver" => "start screensaver|start screen saver|show screensaver|screensaver",
        "system:appearance" => {
            "dark mode|light mode|go dark|go light|make dark|make light|make darker|make brighter|turn on dark mode|turn off dark mode|turn on light mode|switch to dark mode|switch to light mode|use dark mode|use light mode|enable dark mode|disable dark mode|enable light mode|change theme|too bright|screen too bright|mørkt tema|lyst tema"
        }
        "system:mute" => {
            "mute|unmute|mute sound|mute volume|silence|be quiet|quiet|turn off sound|turn off volume|turn on sound|no sound|shut up|sluk lyden|slå lyden fra"
        }
        "system:volume-up" => {
            "louder|make louder|turn up|turn up volume|turn up sound|turn volume up|turn up music|volume up|increase volume|raise volume|too quiet|sound too quiet|too low|can't hear|can't hear anything|skru op|højere"
        }
        "system:volume-down" => {
            "quieter|make quieter|turn down|turn down volume|turn down sound|turn volume down|turn down music|volume down|decrease volume|lower volume|too loud|sound too loud|music too loud|skru ned|lavere"
        }
        "system:trash" => "open trash|show trash|open bin|show deleted files|åbn papirkurven",
        "system:empty-trash" => {
            "empty trash|empty bin|clear trash|take out trash|delete everything in trash|tøm papirkurven"
        }
        "system:eject" => {
            "eject|eject disk|eject disks|eject drive|eject drives|eject usb|unmount disk|unmount drives|remove usb"
        }
        "clipboard" => {
            "what did copy|what did last copy|show copied|things copied|show clipboard|paste something copied earlier|find something copied"
        }
        "create" => {
            "take note|take a note|write note|write down|write something down|make note|new note|write this down|jot down|skriv note|ny note"
        }
        "daily" => "write journal|todays note|open todays note|start journal",
        "notes" => "find note|find notes|show notes|read notes|open notes",
        "emoji" => {
            "find emoji|insert emoji|pick emoji|add emoji|search emojis|need emoji|find smiley"
        }
        "store" => {
            "install extension|find extension|get extensions|add extension|browse extensions"
        }
        "bindings" => "change shortcut|change shortcuts|change hotkeys|set shortcut|set hotkey",
        "settings" => "open settings|change settings|open preferences",
        "switch" => "switch window|change window|show open windows|find window",
        "switch-apps" => "switch app|switch apps|show running apps|show open apps",
        "ai" => "ask question|ask ai|chat|chat with ai|talk to ai",
        "update" => "update|update bloodcast|check for updates|get latest version",
        "window:1" => {
            "left half|move window left|put window left|put window on left|window left|snap left|move left|window to left"
        }
        "window:2" => {
            "right half|move window right|put window right|put window on right|window right|snap right|move right|window to right"
        }
        "window:9" => {
            "maximize|maximise|maximize window|make window bigger|make bigger|make window big|fill screen|full size window|make window fill screen"
        }
        "window:10" => {
            "center|center window|centre window|put window in middle|move window to middle|move window to center"
        }
        "window:11" => "restore window|put window back|move window back",
        "window:12" => {
            "move window to other screen|move window to next screen|move window to other monitor|next display|move window to second screen"
        }
        _ => "",
    }
}

pub(crate) fn command_words(text: &str) -> Vec<String> {
    lower(text)
        .replace('’', "'")
        .replace("today's", "todays")
        .split_ascii_whitespace()
        .map(|raw| raw.trim_matches(['!', '.', '?', ',']))
        .filter(|word| !word.is_empty() && !among(word, FILLERS))
        .map(str::to_owned)
        .collect()
}

pub(crate) fn same_words(a: &[String], b: &[String]) -> bool {
    !a.is_empty() && a.len() == b.len() && a.iter().all(|word| b.contains(word))
}

pub(crate) fn spoken_row(words: &[String], rows: &[Row]) -> Option<Row> {
    let first = words.first()?.as_str();
    rows.iter()
        .find(|row| {
            // The phrase table is already lowercase. Reject unrelated commands
            // before splitting and normalizing their individual alternatives.
            let phrases = spoken_command(&row.id);
            phrases.contains(first)
                && phrases.split('|').any(|phrase| {
                    phrase.contains(first) && same_words(words, &command_words(phrase))
                })
        })
        .cloned()
}

pub(crate) fn commanded(query: &str, catalog: &[Row]) -> Option<Row> {
    if !query.contains(' ') {
        return None;
    }
    let words = command_words(query);
    if words.len() > 7 {
        return None;
    }
    spoken_row(&words, catalog).or_else(|| spoken_row(&words, &window_rows()))
}

pub(crate) fn opened(query: &str, s: &State) -> Option<Row> {
    let lowered = lower(query.trim_ascii());
    let text = after(
        &lowered,
        &["please ", "can you ", "could you ", "i want to ", "let me "],
    )
    .unwrap_or(&lowered);
    let raw = after(
        text,
        &[
            "open up ",
            "open ",
            "launch ",
            "start ",
            "run ",
            "go to ",
            "take me to ",
            "switch to ",
            "show me ",
            "åbn ",
        ],
    )?;
    let mut name = after(raw, &["the ", "my ", "min ", "mine ", "mit "]).unwrap_or(raw);
    for tail in [
        " please",
        " app",
        " application",
        " folder",
        " for me",
        " mappen",
    ] {
        name = name.strip_suffix(tail).map_or(name, str::trim_ascii);
    }
    let folder = match name {
        "downloads" | "overførsler" => "Downloads",
        "documents" | "dokumenter" => "Documents",
        "desktop" | "skrivebordet" => "Desktop",
        "pictures" | "photos folder" | "billeder" => "Pictures",
        "movies" => "Movies",
        "music folder" => "Music",
        _ => "",
    };
    if !folder.is_empty() {
        return Some(Row {
            id: path_in(&s.home, folder),
            title: folder.into(),
            kind: Kind::Folder,
            icon: "folder".into(),
            ..Row::default()
        });
    }
    let matcher = Matcher::new(name);
    let found: Vec<Row> = s
        .catalog
        .iter()
        .filter(|row| !matches!(row.kind, Kind::Snippet | Kind::Quicklink | Kind::Prompt))
        .filter(|row| matcher.starts_word(&row.title))
        .cloned()
        .collect();
    rank(&found, name, &s.settings, false).into_iter().next()
}

pub(crate) fn looked_up(query: &str) -> Option<Row> {
    let text = query.trim_ascii();
    let low = lower(text);
    // The prefixes are measured in the lowercase text and cut from the original.
    if low.len() != text.len() {
        return None;
    }
    let following = |lead: &str| {
        let rest = low.strip_prefix(lead)?;
        let original = text.get(lead.len()..)?;
        (!rest.is_empty()).then(|| original.trim_ascii())
    };
    let web = [
        "search google for ",
        "search the web for ",
        "google ",
        "look up ",
        "søg efter ",
    ];
    if let Some(topic) = web.into_iter().find_map(following) {
        return Some(web_row(topic));
    }
    let files = [
        "find my ",
        "where is my ",
        "where's my ",
        "where did i put my ",
        "find the file ",
        "find file ",
        "find files ",
        "search files for ",
        "search my files for ",
        "find filen ",
    ];
    let mut name = files.into_iter().find_map(following)?;
    for tail in [" file", " files", " document", "?"] {
        if lower(name).ends_with(tail) {
            name = name[..name.len() - tail.len()].trim_ascii();
        }
    }
    Some(file_row(name))
}

pub(crate) fn web_row(query: &str) -> Row {
    let topic = utf8_percent_encode(query, URL_COMPONENT);
    Row {
        id: format!("https://www.google.com/search?q={topic}"),
        title: format!("Search Google for “{query}”"),
        kind: Kind::Fallback,
        icon: "globe".into(),
        actions: vec!["Open in Browser".into(), "Copy URL".into()],
        ..Row::default()
    }
}

pub(crate) fn file_row(query: &str) -> Row {
    Row {
        id: "files".into(),
        title: format!("Search Files for “{query}”"),
        kind: Kind::Fallback,
        icon: "folder".into(),
        preview: query.into(),
        actions: vec!["Search Files".into()],
        ..Row::default()
    }
}

/// Whether a question can go straight to an assistant. macOS always has one built in.
fn has_assistant(settings: &Settings) -> bool {
    cfg!(target_os = "macos") || !settings.ask_provider.is_empty()
}

pub(crate) fn fallback_rows(query: &str, settings: &Settings) -> Vec<Row> {
    let ask = Row {
        id: "ask".into(),
        title: if has_assistant(settings) {
            format!("Ask {}", provider_name(&default_provider(settings)))
        } else {
            "Ask AI".into()
        },
        kind: Kind::Fallback,
        icon: "sparkles".into(),
        actions: vec!["Ask AI".into()],
        ..Row::default()
    };
    let mut rows = vec![ask, web_row(query), file_row(query)];
    for row in &mut rows {
        row.group = format!("Use “{query}” with…");
    }
    rows
}

pub(crate) fn guessable(id: &str) -> bool {
    matches!(id, "system:appearance" | "system:mute" | "system:trash")
        || id.starts_with("system:volume")
        || !id.starts_with("system:")
}

pub(crate) fn understood(s: &State) -> Option<Row> {
    let Reading { query, kind, value } = &s.reading;
    if *query != s.query || value.is_empty() {
        return None;
    }
    match kind.as_str() {
        "calculate" => answer(value, &s.moment, &s.rates),
        "open" => opened(&format!("open {value}"), s),
        "command" => s
            .catalog
            .iter()
            .find(|row| row.title == *value && guessable(&row.id))
            .cloned(),
        _ => None,
    }
}

pub(crate) fn home_rows(s: &State) -> Vec<Row> {
    let mut rows = rank(&s.catalog, &s.query, &s.settings, true);
    let query = s.query.trim_ascii();
    if query.is_empty() || s.filter != 0 {
        return rows;
    }
    let low = lower(query);
    if low.starts_with("https://") || low.starts_with("http://") {
        rows.push(Row {
            id: query.into(),
            title: query.into(),
            kind: Kind::Web,
            icon: "link".into(),
            ..Row::default()
        });
    }
    let first = answer(&s.query, &s.moment, &s.rates)
        .or_else(|| commanded(query, &s.catalog))
        .or_else(|| looked_up(query))
        .or_else(|| opened(query, s))
        .or_else(|| rows.is_empty().then(|| understood(s)).flatten());
    if let Some(row) = first {
        rows.retain(|other| other.id != row.id);
        rows.insert(0, row);
    }
    for row in fallback_rows(query, &s.settings) {
        if !rows.iter().any(|other| other.id == row.id) {
            rows.push(row);
        }
    }
    rows
}

pub(crate) fn unread(s: &State) -> bool {
    let nothing_found = s
        .rows
        .first()
        .is_some_and(|row| row.kind == Kind::Fallback && row.id == "ask");
    if s.reader_off || s.page != Page::Home || s.filter != 0 || !nothing_found {
        return false;
    }
    let words = s.query.split_ascii_whitespace().count();
    (3..=40).contains(&words) && s.query.len() <= 300 && s.reading.query != s.query
}

pub(crate) fn read_job(s: &State) -> Job {
    Job {
        kind: "read".into(),
        argv: vec![helper_path("Assistant"), "read".into()],
        input: s.query.trim_ascii().as_bytes().to_vec(),
        note: s.query.clone(),
        seconds: 8,
        ..Job::default()
    }
}

pub(crate) fn finish_reader(s: &mut State, query: &str, text: &str) {
    let mut parts = text.trim_ascii().split('\t');
    s.reading = Reading {
        query: query.into(),
        kind: parts.next().unwrap_or_default().into(),
        value: parts.next().unwrap_or_default().trim_ascii().into(),
    };
    if s.query != query || s.page != Page::Home || s.selected != 0 {
        return;
    }
    refresh(s);
    s.changed = true;
}

pub(crate) fn ask_now(s: &mut State) {
    let query = s.query.trim_ascii().to_owned();
    // a recent chat carries on, so Tab works as a follow-up too
    expire_chat(s);
    navigate(s, Page::Ask);
    if query.is_empty() {
        return;
    }
    s.query = query;
    refresh(s);
    if s.rows.is_empty() || !has_assistant(&s.settings) {
        return;
    }
    let row = s.rows[s.selected as usize].clone();
    ask_action(s, &row, &action_title(&row));
}
