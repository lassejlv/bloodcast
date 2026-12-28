use std::path::Path;

use crate::app::actions::action_title;
use crate::app::filters::filter_label;
use crate::app::native::{self, draws_pages, flag, path_in};
use crate::app::state::{Page, State};
use crate::extensions::manage::extension_title;
use crate::extensions::store::show_live;
use crate::features::emoji::picker::emoji_grid;
use crate::features::saved::history::preview_media;
use crate::search::catalog::{Kind, Row};

/// How many emoji rows are listed where the platform has no emoji grid.
const EMOJI_ROWS: usize = 200;

pub(crate) fn navigation_depth(s: &State) -> u32 {
    match s.page {
        Page::Home => 0,
        Page::Product => 2,
        Page::Files => 1 + s.visits.len() as u32,
        Page::Plugin => 1 + s.depth as u32,
        Page::Arguments => 1 + s.field as u32,
        Page::Extensions if !s.extension.is_empty() => 2,
        _ => 1,
    }
}

pub(crate) fn loading_results(s: &State) -> bool {
    if !s.rows.is_empty() || !s.detail.is_empty() {
        return false;
    }
    match s.page {
        Page::Store => s.market_busy || (s.store_busy && !show_live(s)),
        Page::Files => s.file_due != 0 || s.file_active,
        Page::Plugin => s.plugin_loading,
        Page::Extensions | Page::Home => s.listing,
        _ => false,
    }
}

pub(crate) fn panel_status(s: &State, loading: bool) -> String {
    if s.page == Page::Store && s.market_busy {
        return "Searching Raycast…".to_owned();
    }
    if !s.status.is_empty() {
        return s.status.clone();
    }
    if loading {
        return "Loading…".to_owned();
    }
    match s.rows.get(s.selected as usize) {
        Some(row) if s.page == Page::Emoji => format!("{} – {}", page_name(s), row.title),
        _ => page_name(s),
    }
}

/// Whether an event only moved the selection, so the native rows can be reused. Pages where the
/// selection also changes the preview or grid need a full render.
pub(crate) fn selection_only(s: &State, kind: u32) -> bool {
    if !matches!(kind, 2 | 3 | 14 | 35 | 36) {
        return false;
    }
    if s.changed || s.reload_files || s.selected >= s.rows.len() as u64 || !s.detail.is_empty() {
        return false;
    }
    match s.page {
        Page::Notes | Page::Clipboard | Page::Product => false,
        Page::Plugin => s.columns == 0,
        Page::Emoji => s.columns > 0 || s.selected < EMOJI_ROWS as u64,
        _ => true,
    }
}

/// Whether compact mode hides the results, until there is a query or the user asks for them.
pub(crate) fn is_compact(s: &State) -> bool {
    s.settings.compact && !s.expanded && s.page == Page::Home && s.query.is_empty() && s.filter == 0
}

pub(crate) fn render(s: &State) {
    let compact = is_compact(s);
    native::compact(flag(compact));
    native::view(if s.page == Page::Plugin {
        s.view.data.as_bytes()
    } else {
        b""
    });
    let masked = match s.page {
        Page::Plugin => s.view.secret,
        Page::Arguments => s.fields[s.field as usize].kind == "password",
        _ => false,
    };
    native::masked(flag(masked));
    #[cfg(target_os = "macos")]
    native::recording(flag(s.page == Page::Hotkey));
    let filter = if s.page == Page::Home && s.filter == 0 && draws_pages() {
        "Ask AI".to_owned()
    } else {
        filter_label(s)
    };
    native::begin(
        flag(s.settings.light),
        flag(s.settings.glass),
        navigation_depth(s),
        s.query.as_bytes(),
        placeholder(s).as_bytes(),
        filter.as_bytes(),
    );
    render_layout(s);
    if compact {
        native::end(0, b"", b"", b"", 0);
        return;
    }
    render_rows(s);
    let action = s
        .rows
        .get(s.selected as usize)
        .map(action_title)
        .unwrap_or_default();
    let loading = loading_results(s);
    let detail = if loading || !s.detail.is_empty() || !s.rows.is_empty() {
        s.detail.as_str()
    } else if !s.status.is_empty() {
        s.status.as_str()
    } else if s.page == Page::Calculator {
        "Try 128 × 1.25"
    } else if s.page == Page::Clipboard && s.query.is_empty() {
        "No copied text yet"
    } else {
        "No results"
    };
    native::end(
        s.selected as u32,
        panel_status(s, loading).as_bytes(),
        action.as_bytes(),
        detail.as_bytes(),
        flag(loading),
    );
}

fn render_layout(s: &State) {
    match s.page {
        Page::Plugin if s.columns > 0 => {
            native::layout(3, b"", b"", s.columns.to_string().as_bytes());
        }
        Page::Emoji if s.columns > 0 => {
            native::layout(4, b"", b"", b"");
            native::grid(emoji_grid(&s.rows).as_bytes());
        }
        Page::Store => native::layout(1, b"", b"", s.market_platform.to_string().as_bytes()),
        Page::Clipboard | Page::Notes | Page::Product => {
            let Some(row) = s.rows.get(s.selected as usize) else {
                native::layout(0, b"", b"", b"");
                return;
            };
            let heading = if row.kind == Kind::Clip {
                &row.subtitle
            } else {
                &row.title
            };
            let preview = if row.kind == Kind::Note {
                // The first line is the note's title, which the heading already shows.
                let end = row.preview.find('\n').unwrap_or(row.preview.len());
                row.preview[end..].trim_ascii_start()
            } else {
                &row.preview
            };
            native::layout(
                2,
                heading.as_bytes(),
                preview.as_bytes(),
                row.info.as_bytes(),
            );
            if row.kind == Kind::Clip && row.subtitle == "Images" {
                preview_media(s, &row.id);
            }
        }
        _ => native::layout(0, b"", b"", b""),
    }
}

fn render_rows(s: &State) {
    let shown = match s.page {
        Page::Emoji if s.columns > 0 => 0,
        Page::Emoji => s.rows.len().min(EMOJI_ROWS),
        _ => s.rows.len(),
    };
    let mut last = String::new();
    for (i, row) in s.rows[..shown].iter().enumerate() {
        let index = i as u32;
        let label = if !row.group.is_empty() {
            row.group.clone()
        } else if s.page == Page::Home {
            "Results".to_owned()
        } else if s.page == Page::Plugin && draws_pages() {
            String::new()
        } else {
            page_name(s)
        };
        let group = if label != last && s.columns == 0 {
            label.as_str()
        } else {
            ""
        };
        let (icon, rgb) = row_icon(s, row);
        let right = if matches!(s.page, Page::Bindings | Page::Home | Page::Extensions)
            && !row.info.is_empty()
        {
            row.info.clone()
        } else {
            meta(row)
        };
        let title = if row.kind == Kind::Emoji {
            format!("{}  {}", row.id, row.title)
        } else {
            row.title.clone()
        };
        native::row(
            index,
            group.as_bytes(),
            title.as_bytes(),
            row.subtitle.as_bytes(),
            right.as_bytes(),
            icon.as_bytes(),
            rgb,
        );
        if !row.card.left.is_empty() {
            native::card(
                index,
                row.card.left.as_bytes(),
                row.card.left_note.as_bytes(),
                row.card.right.as_bytes(),
                row.card.right_note.as_bytes(),
            );
        }
        if s.page == Page::Store {
            native::accessory(index, row.avatar.as_bytes());
        }
        last = label;
    }
}

/// The icon to draw for a row and its tile color, which is 0 for icons drawn without a tile.
fn row_icon(s: &State, row: &Row) -> (String, u32) {
    let tile = |icon: &str| {
        let file = path_in(&s.assets, &format!("icons/{icon}.png"));
        (file, tile_color(icon))
    };
    match row.kind {
        // Linux names application icons by theme, the others load them from the application.
        Kind::App if cfg!(target_os = "linux") => (row.icon.clone(), 0),
        Kind::App | Kind::File | Kind::Folder => (row.id.clone(), 0),
        Kind::Target if row.icon.is_empty() => tile("window"),
        Kind::Target => (row.icon.clone(), 0),
        Kind::Extension | Kind::Result | Kind::Product => {
            if row.icon.is_empty() {
                tile("layers")
            } else if row.icon.contains(['/', '\\']) {
                (row.icon.clone(), 0)
            } else {
                tile(&row.icon)
            }
        }
        _ => tile(&row.icon),
    }
}

pub(crate) fn tile_color(icon: &str) -> u32 {
    match icon {
        "folder" => 0x3698ed,
        "clipboard" => 0x9562df,
        "calculator" => 0xf19a39,
        "layers" => 0xf35668,
        "store" => 0xed4656,
        "monitor" | "window" | "maximize" => 0x398fdf,
        "sparkles" => 0xd0548e,
        "keyboard" | "key" => 0x678cbe,
        "notebook" | "note" | "pen" => 0xe49728,
        "pin" => 0xf15868,
        "command" => 0x547cde,
        "power" => 0xde5149,
        "globe" => 0x3289df,
        "rotate-cw" => 0x27a684,
        "moon" => 0x7173cf,
        "clock" => 0xd88a34,
        "emoji-smile" => 0xf0a92e,
        _ => 0x81858e,
    }
}

pub(crate) fn page_name(s: &State) -> String {
    let name = match s.page {
        Page::Windows => "Window Management",
        Page::Switcher if s.filter == 1 => "Switch Applications",
        Page::Switcher => "Switch Windows",
        Page::Snippets => "Snippets",
        Page::Quicklinks => "Quicklinks",
        Page::Substitute => &s.placeholder,
        Page::Alias => "Set Alias",
        Page::Hotkey => "Set Hotkey",
        Page::Bindings => "Hotkeys and Aliases",
        Page::Ask => "Ask AI",
        Page::Notes => "Search Notes",
        Page::Emoji => "Search Emoji & Symbols",
        Page::Store => "Store",
        Page::Product => "Extension",
        Page::Home => "Bloodcast",
        Page::Clipboard => "Clipboard History",
        Page::Files => "Search Files",
        Page::Extensions if s.extension.is_empty() => "Extensions",
        Page::Extensions => return extension_title(s, &s.extension),
        Page::Calculator => "Calculator",
        Page::Plugin if !s.view.title.is_empty() => &s.view.title,
        Page::Plugin | Page::Arguments => &s.plugin,
    };
    name.to_owned()
}

pub(crate) fn placeholder(s: &State) -> String {
    let hint = match s.page {
        Page::Hotkey if cfg!(target_os = "macos") => "Press or type a shortcut, e.g. Ctrl+Alt+N…",
        Page::Hotkey => "Type a shortcut, e.g. Ctrl+Alt+N…",
        Page::Alias => "Type a short alias…",
        Page::Ask => "Ask a question…",
        Page::Substitute => &s.placeholder,
        Page::Store => "Search Store for Extensions…",
        Page::Product => "Search Commands…",
        Page::Notes => "Search Notes…",
        Page::Emoji => "Search Emoji & Symbols…",
        Page::Clipboard => "Search Clipboard History…",
        Page::Home => match s.filter {
            1 => "Search Applications…",
            2 => "Search Commands…",
            _ => "Search for apps and commands…",
        },
        Page::Calculator => "Enter a calculation…",
        Page::Files if s.dir == s.home => "Search files and folders…",
        Page::Files => {
            let folder = Path::new(&s.dir)
                .file_name()
                .map_or(s.dir.as_str().into(), |name| name.to_string_lossy());
            return format!("Search in {folder}…");
        }
        Page::Switcher if s.filter == 1 => "Search running applications…",
        Page::Switcher => "Search by window title or app…",
        Page::Arguments => &s.fields[s.field as usize].placeholder,
        Page::Plugin if s.placeholder.is_empty() => return format!("Search {}…", s.plugin),
        Page::Plugin => &s.placeholder,
        Page::Extensions | Page::Windows | Page::Bindings | Page::Snippets | Page::Quicklinks => {
            return format!("Search {}…", page_name(s));
        }
    };
    hint.to_owned()
}

pub(crate) fn meta(row: &Row) -> String {
    let text = match row.kind {
        Kind::Note | Kind::Clip | Kind::Emoji | Kind::Result => "",
        Kind::Fallback => "Fallback",
        Kind::Product | Kind::Target => &row.info,
        Kind::App => "Application",
        Kind::Snippet => "Snippet",
        Kind::Quicklink | Kind::Web => "Quicklink",
        Kind::Prompt => "AI Command",
        Kind::Extension => "Extension",
        Kind::Command if row.subtitle.is_empty() => "Command",
        Kind::Command => "",
        Kind::Folder => "Folder",
        Kind::File => "File",
        Kind::Copy => match row.icon.as_str() {
            "calculator" => "Calculator",
            "clock" => "Clock",
            _ => "",
        },
    };
    text.to_owned()
}
