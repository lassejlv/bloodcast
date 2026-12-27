use std::cmp::Reverse;
use std::collections::HashMap;

use crate::app::bindings::Binding;
use crate::search::catalog::{Kind, Row, Settings};
use crate::search::matching::{Match, Matcher, Typos};

/// Lowercases each character on its own, so text and query agree whatever follows them.
/// `str::to_lowercase` turns a final Σ into ς, which would hide "ΣΑΣΑ" from "ΣΑΣ".
pub(crate) fn lower(text: &str) -> String {
    if text.is_ascii() {
        return text.to_ascii_lowercase();
    }
    text.chars()
        .map(|c| c.to_lowercase().next().unwrap_or(c))
        .collect()
}

/// How a row was found, worst first. A better way always comes before a better score.
#[derive(Debug, Clone, Copy)]
enum Found {
    /// The title, with typos.
    Typo,
    /// The keywords or the text of the row.
    Text,
    /// The title, or the start of the alias.
    Title,
    /// The whole title.
    WholeTitle,
    Keyword,
    Alias,
}

/// The priority of a row. Rows found equally well go by `boost`, which stays below 1000, and
/// then by the length of the title.
fn priority(found: Found, title: Option<Match>, boost: u64) -> u64 {
    let (quality, length) = title.map_or((0, 0), |m| (m.quality, m.quality - m.score));
    let quality = (i64::from(quality) + (1 << 20)).clamp(0, (1 << 21) - 1) as u64;
    let shortness = 1023 - length.clamp(0, 1023) as u64;
    ((((found as u64) << 21 | quality) * 1000) + boost) << 10 | shortness
}

/// How early `id` comes in `ids`: 100 for the first, never below 1, and 0 when it's missing.
pub(crate) fn position<S: AsRef<str>>(ids: &[S], id: &str) -> u64 {
    ids.iter()
        .position(|other| other.as_ref() == id)
        .map_or(0, |at| 100_u64.saturating_sub(at as u64).max(1))
}

pub(crate) fn remember(ids: &mut Vec<String>, id: &str, limit: u64) {
    ids.retain(|previous| previous != id);
    ids.insert(0, id.to_owned());
    ids.truncate((limit as usize).max(1));
}

/// Adds `item` to the best `limit` items, best first. Equal items keep their arrival order.
pub(crate) fn insert_top_k<T>(
    items: &mut Vec<T>,
    item: T,
    limit: usize,
    beats: impl Fn(&T, &T) -> bool,
) {
    let at = items.partition_point(|other| !beats(&item, other));
    if at < limit {
        items.truncate(limit - 1);
        items.insert(at, item);
    }
}

fn is_whole(title: &str, matcher: &Matcher) -> bool {
    title.eq_ignore_ascii_case(matcher.text())
        || !title.is_ascii() && lower(title) == matcher.text()
}

/// Whether what's typed is as it stands somewhere in `text`.
fn holds(text: &str, matcher: &Matcher) -> bool {
    !text.is_empty() && lower(text).contains(matcher.text())
}

pub(crate) fn rank(source: &[Row], query: &str, settings: &Settings, home: bool) -> Vec<Row> {
    let matcher = Matcher::new(query);
    let q = matcher.text();
    // Resolve usage, aliases and hotkeys once per query instead of scanning all
    // bindings for every candidate. Keep the first entry, like binding().
    let mut bindings: HashMap<&str, &Binding> = HashMap::new();
    if home {
        for entry in &settings.bindings {
            bindings.entry(&entry.id).or_insert(entry);
        }
    }
    let alias_of = |item: &Row| {
        bindings
            .get(item.id.as_str())
            .map_or("", |b| b.alias.as_str())
    };
    let in_text: Vec<bool> = source
        .iter()
        .map(|item| !q.is_empty() && holds(&item.keywords, &matcher))
        .collect();
    let settled = !q.is_empty()
        && source
            .iter()
            .zip(&in_text)
            .any(|(item, &in_text)| in_text || alias_of(item).starts_with(q));
    let titles: Vec<&str> = source.iter().map(|item| item.title.as_str()).collect();
    let matches = matcher.find_all(&titles, settled);
    let mut out = Vec::new();
    for ((item, title), in_text) in source.iter().zip(matches).zip(in_text) {
        let entry = bindings.get(item.id.as_str());
        let alias = alias_of(item);
        let shortcut = matches!(item.kind, Kind::Snippet | Kind::Quicklink | Kind::Prompt);
        let clean = title.filter(|m| m.clean);
        let (found, title) = if q.is_empty() {
            (Found::Title, None)
        } else if alias == q {
            (Found::Alias, None)
        } else if shortcut && lower(&item.keywords) == q {
            (Found::Keyword, None)
        } else if is_whole(&item.title, &matcher) {
            (Found::WholeTitle, clean)
        } else if alias.starts_with(q) {
            let alias = matcher.find(alias, Typos::Few);
            let best = clean.into_iter().chain(alias).max_by_key(|m| m.quality);
            (Found::Title, best)
        } else if clean.is_some() {
            (Found::Title, clean)
        } else if in_text {
            (Found::Text, None)
        } else if title.is_some() {
            (Found::Typo, title)
        } else {
            continue;
        };
        let (pin, recent) = if home {
            (
                position(&settings.favorites, &item.id),
                position(&settings.recent, &item.id),
            )
        } else {
            (0, 0)
        };
        let mut row = item.clone();
        if !alias.is_empty() {
            row.subtitle = if row.subtitle.is_empty() {
                alias.to_owned()
            } else {
                format!("{alias} · {}", row.subtitle)
            };
        }
        if let Some(entry) = entry
            && !entry.hotkey.is_empty()
        {
            row.info.clone_from(&entry.hotkey);
        }
        let bonus = entry.map_or(0, |b| b.uses.min(30) * 20);
        row.priority = priority(found, title, pin * 2 + recent + bonus);
        if home && q.is_empty() {
            let (group, priority) = if pin > 0 {
                ("Favorites", 500 + pin)
            } else if recent > 0 {
                ("Suggestions", 300 + recent)
            } else if row.kind == Kind::App {
                ("Applications", 1 + bonus / 10)
            } else if row.kind == Kind::Extension {
                ("Extensions", 150)
            } else {
                ("Commands", 100)
            };
            row.group = group.into();
            row.priority = priority;
        }
        out.push(row);
    }
    sort_by_priority(&mut out);
    if home && q.is_empty() {
        let suggestions = out.iter().filter(|r| r.group == "Suggestions").count();
        for row in out
            .iter_mut()
            .filter(|r| r.group == "Applications")
            .take(4_usize.saturating_sub(suggestions))
        {
            row.priority = 250;
            row.group = "Suggestions".into();
        }
        sort_by_priority(&mut out);
    }
    out
}

/// Notes and clipboard entries already own their preview. Search it directly
/// and keep only the matching rows, without duplicating bodies as keywords.
pub(crate) fn rank_previews(rows: Vec<Row>, query: &str) -> Vec<Row> {
    let matcher = Matcher::new(query);
    if matcher.is_empty() {
        return rows;
    }
    let in_text: Vec<bool> = rows
        .iter()
        .map(|row| holds(&row.preview, &matcher))
        .collect();
    let titles: Vec<&str> = rows.iter().map(|row| row.title.as_str()).collect();
    let matches = matcher.find_all(&titles, in_text.contains(&true));
    let mut hits = Vec::new();
    for ((mut row, title), in_text) in rows.into_iter().zip(matches).zip(in_text) {
        let (found, title) = match title {
            _ if is_whole(&row.title, &matcher) => (Found::WholeTitle, title),
            Some(m) if m.clean => (Found::Title, title),
            _ if in_text => (Found::Text, None),
            Some(_) => (Found::Typo, title),
            None => continue,
        };
        row.priority = priority(found, title, 0);
        hits.push(row);
    }
    sort_by_priority(&mut hits);
    hits
}

fn sort_by_priority(rows: &mut [Row]) {
    rows.sort_by_key(|row| Reverse(row.priority));
}
