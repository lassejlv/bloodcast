//! Starting an extension command and collecting its arguments.

use std::cmp::Reverse;

use crate::app::navigation::refresh;
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::extensions::background::turn_on;
use crate::extensions::protocol::{ExtensionView, encode};
use crate::search::catalog::{Argument, Row};
use crate::search::matching::Matcher;

/// Shows the empty page of a command that is starting.
pub(crate) fn open_page(s: &mut State) {
    s.args.clear();
    s.page = Page::Plugin;
    s.plugin_loading = true;
    s.query.clear();
    s.rows.clear();
    s.view = ExtensionView::default();
    s.status = "Loading…".to_owned();
}

pub(crate) fn start_command(s: &mut State) {
    let args = encode(&s.args);
    open_page(s);
    let id = s.command.clone();
    s.view.waiting_without_page = s.installed.iter().any(|row| row.id == id && row.no_view);
    turn_on(s, &id);
    let light = if s.settings.light {
        r#","light":true"#
    } else {
        ""
    };
    s.outbox.push(format!(
        r#"{{"op":"run","id":{},"args":{args}{light}}}"#,
        encode(&id)
    ));
}

/// The options of a dropdown input. An optional one can be skipped.
pub(crate) fn choice_rows(field: &Argument, query: &str) -> Vec<Row> {
    let matcher = Matcher::new(query);
    let titles: Vec<&str> = field.choices.iter().map(|c| c.title.as_str()).collect();
    let mut found: Vec<_> = field
        .choices
        .iter()
        .zip(matcher.find_all(&titles, false))
        .filter_map(|(choice, found)| Some((choice, found?.score)))
        .collect();
    found.sort_by_key(|&(_, score)| Reverse(score));
    let mut rows: Vec<Row> = found
        .into_iter()
        .map(|(choice, _)| Row {
            id: choice.value.clone(),
            title: choice.title.clone(),
            icon: "list".to_owned(),
            group: field.placeholder.clone(),
            actions: vec!["Choose".to_owned()],
            ..Row::default()
        })
        .collect();
    if !field.required && matcher.is_empty() {
        rows.push(Row {
            title: "Skip".to_owned(),
            icon: "arrow-right".to_owned(),
            group: field.placeholder.clone(),
            actions: vec!["Skip".to_owned()],
            ..Row::default()
        });
    }
    rows
}

pub(crate) fn submit_field(s: &mut State) {
    let field = &s.fields[s.field as usize];
    let value = if field.kind != "dropdown" {
        s.query.clone()
    } else {
        s.rows
            .get(s.selected as usize)
            .map(|row| row.id.clone())
            .unwrap_or_default()
    };
    if value.is_empty() && field.required {
        toast(s, Tone::Failure, "Enter a value to continue");
        return;
    }
    if !value.is_empty() {
        s.args.insert(field.name.clone(), value);
    }
    s.query.clear();
    s.field += 1;
    s.status.clear();
    if s.field == s.fields.len() as u64 {
        start_command(s);
    } else {
        refresh(s);
    }
}
