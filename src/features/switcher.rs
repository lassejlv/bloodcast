use std::collections::HashSet;

use crate::app::native;
use crate::app::navigation::refresh;
use crate::app::state::State;
use crate::app::toasts::{Tone, toast};
use crate::search::catalog::{Kind, Row};
use crate::search::ranking::rank;

/// Room for the native list of open windows.
const TARGET_BYTES: usize = 1024 * 1024;

/// The action that opens the Accessibility guide.
pub(crate) const ALLOW_TITLES: &str = "Allow Window Titles…";

pub(crate) fn target_rows(output: &str) -> Vec<Row> {
    let mut rows = Vec::new();
    for (index, line) in (0..).zip(output.lines()) {
        let fields: Vec<&str> = line.split('\t').collect();
        let &[title, app, icon, info] = fields.as_slice() else {
            continue;
        };
        if title.trim_ascii().is_empty() {
            continue;
        }
        rows.push(Row {
            id: format!("target:{index}"),
            title: title.into(),
            subtitle: app.into(),
            keywords: if app.is_empty() { title } else { app }.into(),
            kind: Kind::Target,
            icon: icon.into(),
            info: info.into(),
            target_index: index,
            actions: vec!["Switch To".into(), "Refresh Windows".into()],
            ..Row::default()
        });
    }
    rows
}

pub(crate) fn switcher_rows(s: &State) -> Vec<Row> {
    let mut candidates = Vec::new();
    let mut seen = HashSet::new();
    for target in &s.targets {
        if s.filter == 2 && target.info != "Minimized" {
            continue;
        }
        if s.filter != 1 {
            candidates.push(target.clone());
        } else if seen.insert(&target.keywords) {
            candidates.push(Row {
                title: target.keywords.clone(),
                subtitle: String::new(),
                info: "Application".into(),
                ..target.clone()
            });
        }
    }
    rank(&candidates, &s.query, &s.settings, false)
}

pub(crate) fn snapshot_windows(s: &mut State) {
    let mut bytes = vec![0; TARGET_BYTES];
    let count = native::targets(&mut bytes) as usize;
    s.targets.clear();
    s.status.clear();
    if let Some(output) = bytes.get(..count) {
        s.targets = target_rows(&String::from_utf8_lossy(output));
        if s.targets.is_empty() {
            s.status = "No other windows are open".into();
        } else if !native::access() && s.filter != 1 {
            s.status = "Window titles need Accessibility access".into();
            for target in &mut s.targets {
                target.actions.push(ALLOW_TITLES.into());
            }
        }
    } else {
        s.status = "This desktop doesn’t expose a window list".into();
    }
    refresh(s);
}

pub(crate) fn switch_target(s: &mut State, index: u32, action: u64) {
    if action != 0 {
        snapshot_windows(s);
        return;
    }
    if native::focus(index) == 1 {
        s.hide = true;
        return;
    }
    snapshot_windows(s);
    toast(
        s,
        Tone::Failure,
        "Couldn’t focus that window. The list has been refreshed.",
    );
}
