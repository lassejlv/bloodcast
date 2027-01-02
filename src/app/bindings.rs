use serde::{Deserialize, Serialize};

use crate::app::actions::can_pin;
use crate::app::native;
use crate::app::navigation::navigate;
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, toast};
use crate::search::catalog::{Row, Settings};
use crate::search::ranking::{lower, remember};

const CTRL: u32 = 1;
const ALT: u32 = 2;
const SHIFT: u32 = 4;
const SUPER: u32 = 8;

/// What [`native::bind`] returns when macOS has a shortcut of its own on the same keys.
const RESERVED: u32 = 2;

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct Binding {
    pub(crate) id: String,
    #[serde(default)]
    pub(crate) alias: String,
    #[serde(default)]
    pub(crate) hotkey: String,
    #[serde(default)]
    pub(crate) slot: u32,
    #[serde(default)]
    pub(crate) uses: u64,
}

pub(crate) fn binding(settings: &Settings, id: &str) -> Binding {
    settings
        .bindings
        .iter()
        .find(|entry| entry.id == id)
        .cloned()
        .unwrap_or_else(|| Binding {
            id: id.to_owned(),
            ..Binding::default()
        })
}

pub(crate) fn put_binding(settings: &mut Settings, entry: &Binding) {
    settings.bindings.retain(|b| b.id != entry.id);
    if !entry.alias.is_empty() || !entry.hotkey.is_empty() || entry.uses > 0 {
        settings.bindings.push(entry.clone());
    }
}

pub(crate) fn record_launch(s: &mut State, row: &Row) {
    if s.page != Page::Home || !can_pin(row) || row.id == "quit" || row.id == "refresh" {
        return;
    }
    let mut entry = binding(&s.settings, &row.id);
    if entry.uses < 100_000 {
        entry.uses += 1;
    }
    put_binding(&mut s.settings, &entry);
    remember(&mut s.settings.recent, &row.id, 4);
    s.save = true;
}

/// Parses a shortcut into its modifier bits, key code and normalized title.
pub(crate) fn chord(text: &str) -> Option<(u32, u32, String)> {
    let text = lower(&text.replace(' ', ""));
    let (modifiers, key) = match text.strip_suffix("++") {
        Some(modifiers) => (modifiers, "+"),
        None => text.rsplit_once('+')?,
    };
    let mut key = key.to_uppercase();
    let mut characters = key.chars();
    let code = match (key.as_str(), characters.next(), characters.next()) {
        (_, Some(c), None) if c.is_ascii_uppercase() || c.is_ascii_digit() => u32::from(c),
        ("SPACE", ..) => u32::from(' '),
        _ if !cfg!(target_os = "macos") => return None,
        ("LEFT" | "←", ..) => 0xF702,
        ("RIGHT" | "→", ..) => 0xF703,
        ("DOWN" | "↓", ..) => 0xF701,
        ("UP" | "↑", ..) => 0xF700,
        // The native side finds the key that types this character on the current layout.
        (_, Some(c), None) if !c.is_control() && !c.is_whitespace() => u32::from(c),
        _ => return None,
    };
    // named keys read as words, like Space or Left
    let named = match code {
        0x20 => Some("Space"),
        0xF702 => Some("Left"),
        0xF703 => Some("Right"),
        0xF701 => Some("Down"),
        0xF700 => Some("Up"),
        _ => None,
    };
    if let Some(name) = named {
        name.clone_into(&mut key);
    }
    let mut mods = 0;
    for part in modifiers.split('+') {
        let bit = match part {
            "ctrl" | "control" => CTRL,
            "option" | "opt" | "alt" => ALT,
            "shift" => SHIFT,
            "cmd" | "command" | "super" | "win" => SUPER,
            _ => return None,
        };
        if mods & bit != 0 {
            return None;
        }
        mods |= bit;
    }
    if mods & (CTRL | ALT | SUPER) == 0 {
        return None;
    }
    let mac = cfg!(target_os = "macos");
    let mut title = String::new();
    if mods & CTRL != 0 {
        title.push_str("Ctrl+");
    }
    if mods & ALT != 0 {
        title.push_str(if mac { "Option+" } else { "Alt+" });
    }
    if mods & SHIFT != 0 {
        title.push_str("Shift+");
    }
    if mods & SUPER != 0 {
        title.push_str(if mac { "Cmd+" } else { "Super+" });
    }
    title.push_str(&key);
    Some((mods, code, title))
}

/// The lowest unused slot from 1 to 256, or 0 when all are taken.
pub(crate) fn free_slot(entries: &[Binding]) -> u32 {
    (1..=256)
        .find(|slot| !entries.iter().any(|b| b.slot == *slot))
        .unwrap_or(0)
}

pub(crate) fn apply_hotkey(entry: &Binding) -> bool {
    if entry.hotkey.is_empty() {
        native::bind(entry.slot, 0, 0);
        return true;
    }
    let Some((mods, code, _)) = chord(&entry.hotkey) else {
        return false;
    };
    native::bind(entry.slot, mods, code) != 0
}

pub(crate) fn restore_keys(s: &mut State) {
    let entries = s.settings.bindings.clone();
    for entry in &entries {
        if entry.slot == 0 || entry.hotkey.is_empty() {
            continue;
        }
        if !s.catalog.iter().any(|row| row.id == entry.id) {
            continue;
        }
        if !apply_hotkey(entry) {
            toast(
                s,
                Tone::Failure,
                &format!("Shortcut unavailable: {}", entry.hotkey),
            );
        }
    }
}

/// bind a global shortcut to a home row, or remove it when `text` is empty
///
/// @param s app state
/// @param id row the shortcut opens
/// @param text shortcut as typed or pressed, like Ctrl+Cmd+Space
///
/// @returns a heads-up when it works but macOS has the keys too, or why the shortcut couldn't be used
pub(crate) fn set_hotkey(s: &mut State, id: &str, text: &str) -> Result<Option<String>, String> {
    let mut notice = None;
    let mut entry = binding(&s.settings, id);
    if text.is_empty() {
        if entry.slot != 0 {
            native::bind(entry.slot, 0, 0);
        }
        entry.hotkey.clear();
        entry.slot = 0;
    } else {
        let Some((mods, code, name)) = chord(text) else {
            let hint = if cfg!(target_os = "macos") {
                "Hold Ctrl, Option or Cmd with a key, like Ctrl+Cmd+Space"
            } else {
                "Hold Ctrl, Alt or Super with a letter, number or Space, like Ctrl+Alt+N"
            };
            return Err(hint.to_owned());
        };
        if name == entry.hotkey {
            return Ok(None);
        }
        if s.settings
            .bindings
            .iter()
            .any(|b| b.id != id && b.hotkey == name)
        {
            return Err(format!("{name} already opens something else in Cuebar"));
        }
        let slot = free_slot(&s.settings.bindings);
        let bound = if slot == 0 {
            0
        } else {
            native::bind(slot, mods, code)
        };
        // registered anyway, because some of these are hidden system defaults nobody can turn off,
        // like ⌃⌘ Space for the emoji viewer, and cuebar usually hears them first
        if bound == RESERVED {
            notice = Some(format!(
                "macOS has its own {name} too. If Cuebar doesn’t open, pick another shortcut."
            ));
        }
        if bound == 0 {
            return Err("Shortcut in use or unsupported on this desktop".to_owned());
        }
        if entry.slot != 0 {
            native::bind(entry.slot, 0, 0);
        }
        entry.slot = slot;
        entry.hotkey = name;
    }
    put_binding(&mut s.settings, &entry);
    s.save = true;
    Ok(notice)
}

pub(crate) fn configure_key(s: &mut State) {
    let value = s.query.trim_ascii().to_owned();
    if s.page == Page::Hotkey {
        let id = s.target.id.clone();
        match set_hotkey(s, &id, &value) {
            Ok(notice) => {
                navigate(s, Page::Home);
                if let Some(text) = notice {
                    toast(s, Tone::Info, &text);
                }
            }
            Err(reason) => toast(s, Tone::Failure, &reason),
        }
        return;
    }
    let mut entry = binding(&s.settings, &s.target.id);
    let alias = lower(&value);
    if alias.len() > 32 || alias.contains(' ') {
        toast(s, Tone::Failure, "Use one word, up to 32 bytes");
        return;
    }
    let taken = |b: &Binding| b.id != entry.id && b.alias == alias;
    if !alias.is_empty() && s.settings.bindings.iter().any(taken) {
        toast(s, Tone::Failure, "That alias is already in use");
        return;
    }
    entry.alias = alias;
    put_binding(&mut s.settings, &entry);
    s.save = true;
    navigate(s, Page::Home);
}
