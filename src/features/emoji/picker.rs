use std::cmp::Reverse;

use serde::{Deserialize, Serialize};

use crate::app::commands::paste;
use crate::app::filters::filter_label;
use crate::app::native::{self, path_in};
use crate::app::navigation::{navigate, refresh};
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::features::emoji::search::{load_emoji, search_emoji};
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::lower;

const FREQUENT: &str = "Frequently Used";
const REMOVE_FREQUENT: &str = "Remove from Frequently Used";
/// The skin tone that `Emoji::light` is drawn with, and that the others replace.
const LIGHT_TONE: &str = "\u{1F3FB}";

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub(crate) struct EmojiUse {
    pub(crate) glyph: String,
    #[serde(default)]
    pub(crate) uses: u64,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct Emoji {
    pub(crate) glyph: String,
    pub(crate) title: String,
    pub(crate) name: String,
    pub(crate) group: String,
    pub(crate) light: String,
    pub(crate) words: String,
}

pub(crate) fn titled(text: &str) -> String {
    let words: Vec<String> = text
        .split_ascii_whitespace()
        .map(|word| {
            let mut rest = word.chars();
            let first = rest.next();
            first
                .into_iter()
                .flat_map(char::to_uppercase)
                .chain(rest)
                .collect()
        })
        .collect();
    words.join(" ")
}

pub(crate) fn parse_emoji(text: &str, version: u64) -> Vec<Emoji> {
    let mut list = Vec::new();
    for line in text.split('\n') {
        let parts: Vec<&str> = line.split('\t').collect();
        let &[glyph, name, group, light, since, words] = parts.as_slice() else {
            continue;
        };
        if since.parse().unwrap_or(9999_u64) > version {
            continue;
        }
        list.push(Emoji {
            glyph: glyph.into(),
            title: titled(name),
            name: format!(" {} ", lower(name)),
            group: group.into(),
            light: light.into(),
            words: format!(" {} ", lower(words)),
        });
    }
    list
}

pub(crate) fn open_emoji(s: &mut State) {
    if s.emojis.is_empty() {
        let read = |name| std::fs::read_to_string(path_in(&s.assets, name)).unwrap_or_default();
        let text = read("data/emoji.txt");
        let meanings = read("data/emoji-meanings.txt");
        load_emoji(s, &text, &meanings, native::emoji_version().into());
    }
    navigate(s, Page::Emoji);
}

pub(crate) fn skin_tones() -> [&'static str; 6] {
    [
        "Default Skin Tone",
        "Light Skin Tone",
        "Medium-Light Skin Tone",
        "Medium Skin Tone",
        "Medium-Dark Skin Tone",
        "Dark Skin Tone",
    ]
}

pub(crate) fn toned(item: &Emoji, tone: u64) -> String {
    let mark = match tone {
        1 => LIGHT_TONE,
        2 => "\u{1F3FC}",
        3 => "\u{1F3FD}",
        4 => "\u{1F3FE}",
        5 => "\u{1F3FF}",
        _ => return item.glyph.clone(),
    };
    if item.light.is_empty() {
        return item.glyph.clone();
    }
    item.light.replace(LIGHT_TONE, mark)
}

pub(crate) fn emoji_row(s: &State, item: &Emoji, group: &str) -> Row {
    let mut actions = Vec::new();
    if s.capabilities & 16 != 0 {
        actions.push("Paste".to_owned());
    }
    actions.push("Copy to Clipboard".into());
    if group == FREQUENT {
        actions.push(REMOVE_FREQUENT.into());
    }
    if !item.light.is_empty() {
        let others = (0..)
            .zip(skin_tones())
            .filter(|&(tone, _)| tone != s.settings.skin_tone);
        actions.extend(others.map(|(_, label)| label.to_owned()));
    }
    Row {
        id: toned(item, s.settings.skin_tone),
        title: item.title.clone(),
        kind: Kind::Emoji,
        icon: "emoji-smile".into(),
        group: group.into(),
        preview: item.glyph.clone(),
        actions,
        ..Row::default()
    }
}

pub(crate) fn emoji_rows(s: &State) -> Vec<Row> {
    let query = lower(s.query.trim_ascii());
    let filter = filter_label(s);
    if !query.is_empty() {
        return search_emoji(s, &query, &filter)
            .into_iter()
            .map(|at| emoji_row(s, &s.emojis[at as usize], "Results"))
            .collect();
    }
    let mut rows = Vec::new();
    if s.filter == 0 {
        let mut uses: Vec<&EmojiUse> = s.settings.emoji.iter().collect();
        uses.sort_by_key(|used| Reverse(used.uses));
        let frequent = uses
            .into_iter()
            .filter_map(|used| s.emojis.iter().find(|item| item.glyph == used.glyph));
        rows.extend(frequent.take(16).map(|item| emoji_row(s, item, FREQUENT)));
    }
    rows.extend(
        s.emojis
            .iter()
            .filter(|item| s.filter == 0 || item.group == filter)
            .map(|item| emoji_row(s, item, &item.group)),
    );
    rows
}

pub(crate) fn section_end(rows: &[Row], start: u64) -> u64 {
    let section = rows.get(start as usize..).unwrap_or_default();
    let len = section
        .iter()
        .take_while(|row| row.group == section[0].group)
        .count();
    start + len as u64
}

pub(crate) fn emoji_step(s: &mut State, down: bool) {
    let columns = s.columns;
    if s.rows.is_empty() {
        return;
    }
    let mut previous = 0;
    let mut start = 0;
    let mut end = section_end(&s.rows, 0);
    while s.selected >= end {
        previous = start;
        start = end;
        end = section_end(&s.rows, start);
    }
    let at = s.selected - start;
    let column = at % columns;
    let last = end - 1;
    if down {
        if s.selected + columns <= last {
            s.selected += columns;
        } else if at / columns < (last - start) / columns {
            s.selected = last;
        } else if end < s.rows.len() as u64 {
            let limit = section_end(&s.rows, end) - 1;
            s.selected = (end + column).min(limit);
        }
    } else if at >= columns {
        s.selected -= columns;
    } else if start > 0 {
        let limit = start - 1;
        let row = previous + (limit - previous) / columns * columns;
        s.selected = (row + column).min(limit);
    }
}

pub(crate) fn emoji_used(s: &mut State, glyph: &str) {
    let mut current = EmojiUse {
        glyph: glyph.to_owned(),
        uses: 1,
    };
    let mut uses = Vec::new();
    for used in s.settings.emoji.drain(..) {
        if used.glyph == glyph {
            current.uses = used.uses + 1;
        } else if uses.len() < 63 {
            uses.push(used);
        }
    }
    uses.insert(0, current);
    s.settings.emoji = uses;
    s.save = true;
}

pub(crate) fn emoji_action(s: &mut State, row: &Row, label: &str) {
    if let Some(tone) = skin_tones().iter().position(|&tone| tone == label) {
        s.settings.skin_tone = tone as u64;
        s.save = true;
        let at = s.selected;
        refresh(s);
        s.selected = at;
        return;
    }
    if label == REMOVE_FREQUENT {
        s.settings.emoji.retain(|used| used.glyph != row.preview);
        s.save = true;
        refresh(s);
        return;
    }
    let pasted = if label == "Paste" {
        paste(s, 0, row.id.as_bytes())
    } else {
        0
    };
    if pasted == 1 {
        s.hide = true;
    } else if pasted == 2 {
        s.status = format!("Copied {}", row.id);
    } else if native::copy(row.id.as_bytes()) == 1 {
        s.hide = s.hotkey;
        s.status = format!("Copied {}", row.id);
        if label == "Paste" && cfg!(target_os = "macos") {
            toast(s, Tone::Info, "Paste unavailable. Copied instead.");
        }
    } else {
        toast(s, Tone::Failure, &format!("Couldn’t copy {}", row.id));
        return;
    }
    emoji_used(s, &row.preview);
}

pub(crate) fn emoji_grid(rows: &[Row]) -> String {
    rows.iter()
        .map(|row| format!("{}\t{}\n", row.group, row.id))
        .collect()
}
