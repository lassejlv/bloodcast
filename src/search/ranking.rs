use std::cmp::Reverse;
use std::collections::HashMap;

use crate::app::bindings::Binding;
use crate::search::catalog::{Kind, Row, Settings};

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

pub(crate) fn score(text: &str, q: &str) -> u64 {
    if q.is_empty() {
        return 1;
    }
    let s = lower(text);
    if s == q {
        return 1000;
    }
    if s.starts_with(q) {
        return 800;
    }
    if q.len() > s.len() {
        return 0;
    }
    // Text that holds `q` also has its letters in order, so most text is ruled out by this alone.
    let scattered = scattered_score(s.as_bytes(), q.as_bytes());
    if scattered > 0 && s.contains(q) {
        return if s.contains(&format!(" {q}")) {
            700
        } else {
            600
        };
    }
    scattered
}

/// Scores `q` when its bytes come in order somewhere in `s`, best at word starts and side by side.
fn scattered_score(s: &[u8], q: &[u8]) -> u64 {
    let mut pos = 0;
    let mut bonus = 0;
    let mut last = 0;
    for (i, &byte) in s.iter().enumerate() {
        if byte != q[pos] {
            continue;
        }
        if i == 0 || s[i - 1] == b' ' {
            bonus += 8;
        }
        if pos > 0 && last + 1 == i {
            bonus += 3;
        }
        pos += 1;
        last = i;
        if pos == q.len() {
            return 200 + bonus.min(300);
        }
    }
    0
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

pub(crate) fn rank(source: &[Row], query: &str, settings: &Settings, home: bool) -> Vec<Row> {
    let q = lower(query.trim_ascii());
    // Resolve usage, aliases and hotkeys once per query instead of scanning all
    // bindings for every candidate. Keep the first entry, like binding().
    let mut bindings: HashMap<&str, &Binding> = HashMap::new();
    if home {
        for entry in &settings.bindings {
            bindings.entry(&entry.id).or_insert(entry);
        }
    }
    let mut out = Vec::new();
    for item in source {
        let entry = bindings.get(item.id.as_str());
        let alias = entry.map_or("", |b| b.alias.as_str());
        let shortcut = matches!(item.kind, Kind::Snippet | Kind::Quicklink | Kind::Prompt);
        let mut weight = score(&item.title, &q);
        if !q.is_empty() {
            if alias == q {
                weight = 1300;
            } else if shortcut && lower(&item.keywords) == q {
                weight = 1100;
            } else if alias.starts_with(&q) && weight < 800 {
                weight = 800;
            }
        }
        if weight == 0 && !item.keywords.is_empty() && lower(&item.keywords).contains(&q) {
            weight = 150;
        }
        if weight == 0 {
            continue;
        }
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
        row.priority = weight * 1000 + pin * 2 + recent + bonus;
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
pub(crate) fn rank_previews(mut rows: Vec<Row>, query: &str) -> Vec<Row> {
    let q = lower(query.trim_ascii());
    if q.is_empty() {
        return rows;
    }
    for row in &mut rows {
        let mut weight = score(&row.title, &q);
        if weight == 0 && lower(&row.preview).contains(&q) {
            weight = 150;
        }
        row.priority = weight * 1000;
    }
    rows.retain(|row| row.priority != 0);
    sort_by_priority(&mut rows);
    rows
}

fn sort_by_priority(rows: &mut [Row]) {
    rows.sort_by_key(|row| Reverse(row.priority));
}
